# ge iOS app-project generator — replaces ge/tools/ios-template/CMakeLists.txt.in.
#
# Consumer pattern (e.g. multimaze2/ios/project.rb):
#
#   require_relative '../ge/tools/ios-build/build_project'
#
#   GE::IOS::ProjectBuilder.new(
#     app_name: 'MultiMaze',
#     bundle_id: 'com.squz.multimaze',
#     marketing_version: '3.0.0',
#     build_number: '1',
#     game_sources: Dir.glob('src/*.cpp') + Dir.glob('src/*.mm'),
#     resources: [
#       'data/atlas.png',
#       'data/quadrants.png',
#       'data/menu',
#       'data/fonts',
#       'data/audio',
#       'shaders/metal',
#     ],
#   ).generate
#
# Consumer's `make ios` becomes `bundle exec ruby ios/project.rb`.
#
# Output: ios/<AppName>.xcodeproj/ (gitignored).
#
# Why Ruby + xcodeproj (not CMake's Xcode generator, not XcodeGen YAML):
# - CMake's Xcode generator hardcodes CODE_SIGN_STYLE = Automatic, which
#   under CLI archive picks the personal dev cert instead of the squz
#   distribution cert. Working around with fastlane xcargs broke the
#   export step with "Unknown Distribution Error".
# - XcodeGen YAML's main advantage (human-authorability) doesn't apply
#   when we're generating programmatically anyway. xcodeproj is a Ruby
#   library — same language as fastlane, full programmatic control over
#   the .pbxproj data model, no DSL ceiling.
# See [[squz-cert-policy]] for signing requirements; T35 for the pivot.

require 'xcodeproj'
require 'pathname'
require 'fileutils'
require 'set'
require 'shellwords'

module GE
  module IOS
    # Sources from ge that the consumer still compiles inline.
    #
    # Almost all engine sources moved into the prebuilt libge.a (T71
    # Phase 2) — see tools/prebuild-vendor-ios-arm64.sh for the source
    # list cooked into the .a. The Swift file stays here because Swift
    # integration with a static lib still needs the consumer's
    # bridging-header config, and the cost (~1 Swift file) is trivial.
    GE_DIRECT_SOURCES = %w[
      src/iap_apple.swift
    ].freeze
    GE_ENGINE_MODES = %i[prebuilt source].freeze

    # 🎯T252 Identity of a development-signed build, installed from a developer
    # machine beside the App Store app. Derived, never configured per game.
    DEV_BUNDLE_SUFFIX = '.dev'
    DEV_NAME_SUFFIX = ' Dev'
    DEV_APP_ICON_NAME = 'AppIconDev'
    STORE_APP_ICON_NAME = 'AppIcon'
    # Entitlements that claim the store app's identity: its universal-link
    # domains, its push topic, its groups, containers and keychain. A `.dev`
    # install must not claim them (🎯T252). The derived dev entitlements drop
    # these keys and keep the rest (game-center, ...). A game that wants one on
    # its dev install, push say, names a file in `dev_entitlements:`.
    # Why a dev build asks for the microphone: spoken play-test commentary.
    DEV_MICROPHONE_USAGE = 'Development build: what you say while playing is sent to ' \
                           'your Mac as play-test notes. Mute with a three-finger tap.'
    DEV_DROPPED_ENTITLEMENTS = %w[
      com.apple.developer.associated-domains
      aps-environment
      com.apple.security.application-groups
      com.apple.developer.icloud-container-identifiers
      com.apple.developer.icloud-services
      com.apple.developer.ubiquity-container-identifiers
      com.apple.developer.ubiquity-kvstore-identifier
      keychain-access-groups
      com.apple.developer.in-app-payments
      com.apple.developer.pass-type-identifiers
    ].freeze

    # iOS frameworks ge needs: SDL3 + sokol/Metal + audio + StoreKit etc.
    FRAMEWORKS = %w[
      Foundation UIKit
      Metal MetalKit
      QuartzCore IOKit IOSurface
      CoreGraphics CoreServices CoreFoundation CoreBluetooth
      CoreMedia CoreVideo
      AudioToolbox AVFoundation
      GameController CoreHaptics CoreMotion
      VideoToolbox Security OpenGLES ImageIO CoreText StoreKit
    ].freeze

    # Linker libs:
    # - SDL3 et al.: prebuilt xcframeworks under ge/vendor/sdl3/ (legacy).
    # - ge: engine itself, prebuilt under ge/prebuilt/ios-arm64/libge.a
    #   (T71 Phase 2). Listed first so ge symbols are resolved before
    #   vendor libs (e.g. ge::log uses spdlog template instantiations).
    # - box2d/{lunasvg,plutovg,sqlite3,lz4}_ge/liteparser:
    #   prebuilt under ge/prebuilt/ios-arm64/ (T71). Built via
    #   `make prebuild`; refreshed when bumping vendor submodules. The _ge
    #   suffix on lunasvg/plutovg/sqlite3/lz4 avoids name collision with
    #   SDL3's own bundled plutosvg/plutovg and any system-installed sqlite3.
    # - T38: bgfx/bx/bimg removed (engine migrated to sokol_gfx; the
    #   single-header sokol_gfx.h is included at SOKOL_IMPL time inside
    #   libge.a so no separate prebuilt static lib).
    LINKER_LIBS = %w[
      ge
      SDL3 SDL3_image SDL3_ttf
      freetype harfbuzz plutosvg plutovg
      box2d
      lunasvg_ge plutovg_ge sqlite3_ge lz4_ge liteparser
    ].freeze

    class ProjectBuilder
      attr_reader :project, :app_target

      def initialize(
        app_name:,
        bundle_id:,
        marketing_version:,
        build_number:,
        game_sources:,
        ios_dir: nil,
        project_root: nil,
        ge_root: nil,
        info_plist: nil,
        assets_xcassets: nil,
        resources: [],
        display_name: nil,
        team_id: ENV.fetch('APPLE_TEAM_ID'),
        signing_profile: nil,
        # Device signing mode — how the build is signed, nothing more:
        #   :appstore (default) — Manual + match AppStore profile + Apple
        #     Distribution (Squz). For release/TestFlight via gym.
        #   :development — Automatic + Apple Development. Per-developer cert,
        #     no match; pair the build with `xcodebuild
        #     -allowProvisioningUpdates`. Used to install on a developer's own
        #     registered test devices, and to archive for the store on a
        #     machine with no match profile (the export re-signs it).
        #     Resolved from GE_IOS_SIGNING when not passed explicitly.
        signing: nil,
        # What the build is FOR (🎯T252). The app's identity (bundle id, name,
        # icon, entitlements) follows this and never the signing mode, because
        # both purposes can be development-signed:
        #   :store — a build that is archived, exported or shipped. Store id,
        #     name, icon and the game's full entitlements. Default whenever
        #     signing is :appstore.
        #   :dev   — a dev install beside the store app: `<id>.dev`, "<name>
        #     Dev", the badged icon, identity-bound entitlements dropped.
        #     Needs :development signing.
        # Resolved from GE_IOS_PURPOSE (store | dev) when not passed. A lane
        # that signs for development must state it: development signing alone
        # says nothing about what the build is for, and guessing wrong either
        # way ships the wrong app (a dev id to the store, or a store id over
        # the owner's installed app).
        purpose: nil,
        # Optional: the xcodeproj file name, relative to ios/ (default
        # "<app_name>.xcodeproj", or GE_IOS_XCODEPROJ). A lane that needs a dev
        # and a store project side by side names one of them.
        xcodeproj: nil,
        # The game's entitlements file, path relative to ios/ (or absolute).
        # Wired to CODE_SIGN_ENTITLEMENTS on every configuration. Development
        # signing (🎯T252) wires a derived copy instead, with the store app's
        # identity-bound keys dropped (DEV_DROPPED_ENTITLEMENTS); a game keeps
        # the store file as its only entitlements source.
        entitlements: nil,
        # Optional: a file of the game's own that replaces the derived copy on
        # development builds, for a game that wants push on its dev install.
        dev_entitlements: nil,
        deployment_target: '16.3',
        device_family: '1,2', # 1=iPhone, 2=iPad
        extra_defines: [],
        # :prebuilt links ge/prebuilt/*/libge.a (release/CI default).
        # :source compiles ge C/C++/ObjC++ sources into the app target while
        # still linking vendor prebuilts. Use for local ge iteration so source
        # edits don't require re-cooking libge.a first.
        engine_mode: :prebuilt,
        # When true, the generated xcodeproj supports both iphoneos and
        # iphonesimulator destinations — LIBRARY_SEARCH_PATHS picks the
        # right prebuilt subdir per SDK, and code-sign settings relax
        # for sim builds (no provisioning profile needed). Default false
        # for backwards compatibility with existing distribution
        # consumers (e.g. multimaze2's release pipeline) (🎯T73.2).
        simulator: false
      )
        @app_name = app_name
        @store_bundle_id = bundle_id
        @marketing_version = marketing_version
        @build_number = build_number
        @store_display_name = display_name || app_name
        @team_id = team_id
        @signing_profile = signing_profile || "match AppStore #{bundle_id}"
        @signing = (signing || ENV.fetch('GE_IOS_SIGNING', 'appstore')).to_sym
        unless %i[appstore development].include?(@signing)
          raise ArgumentError, "signing must be :appstore or :development (got #{@signing})"
        end
        @purpose = resolve_purpose(purpose)
        # 🎯T252 Identity follows the build's purpose, stated by the lane. A
        # dev install gets its own id, name and icon and sits beside the App
        # Store app instead of replacing it; a store build (archive, export,
        # ship) keeps the store values whatever it is signed with. Derived
        # here so no game configures it.
        @bundle_id = dev? ? "#{bundle_id}#{DEV_BUNDLE_SUFFIX}" : bundle_id
        @display_name = dev? ? "#{@store_display_name}#{DEV_NAME_SUFFIX}" : @store_display_name
        @app_icon_name = STORE_APP_ICON_NAME
        if dev? && !@bundle_id.end_with?(DEV_BUNDLE_SUFFIX)
          raise ArgumentError, "a dev build must produce a #{DEV_BUNDLE_SUFFIX} bundle id (got #{@bundle_id})"
        end
        if !dev? && @bundle_id != bundle_id
          raise ArgumentError, "a store build must keep the store bundle id #{bundle_id} (got #{@bundle_id})"
        end
        @deployment_target = deployment_target
        @device_family = device_family
        @extra_defines = extra_defines
        @engine_mode = engine_mode.to_sym
        unless GE_ENGINE_MODES.include?(@engine_mode)
          raise ArgumentError, "engine_mode must be one of #{GE_ENGINE_MODES.join(', ')}"
        end
        @simulator = simulator

        # Path defaults — assume the consumer's invocation is from the
        # repo root (e.g. `bundle exec ruby ios/project.rb` from the
        # multimaze2 root).
        @project_root = File.expand_path(project_root || Dir.pwd)
        @ios_dir      = File.expand_path(ios_dir      || File.join(@project_root, 'ios'))
        @ge_root      = File.expand_path(ge_root      || File.join(@project_root, 'ge'))
        @info_plist   = info_plist      || File.join(@ios_dir, 'Info.plist')
        @assets_xcassets = assets_xcassets || File.join(@ios_dir, 'Assets.xcassets')
        @storekit_config = File.join(@ios_dir, 'StoreKit.storekit')
        @entitlements = entitlements && File.expand_path(entitlements, @ios_dir)
        @dev_entitlements_src = dev_entitlements && File.expand_path(dev_entitlements, @ios_dir)

        @game_sources_abs = game_sources.map { |p| File.expand_path(p, @project_root) }
        @resources = resources # array of relative-to-project_root paths (files or dirs)

        xcodeproj ||= ENV['GE_IOS_XCODEPROJ'].to_s.strip
        xcodeproj = "#{@app_name}.xcodeproj" if xcodeproj.empty?
        @xcodeproj_path = File.expand_path(xcodeproj, @ios_dir)
        unless File.dirname(@xcodeproj_path) == @ios_dir
          raise ArgumentError, "the xcodeproj sits in #{@ios_dir} so SRCROOT stays there (got #{@xcodeproj_path})"
        end

        if dev?
          # The badged icon is generated by `make ge/app-icons` (icon-gen
          # --badge). A game with no icons/icon.svg has none, and keeps the
          # store icon; the name still tells the two apps apart.
          dev_icon = File.join(@assets_xcassets, "#{DEV_APP_ICON_NAME}.appiconset")
          @app_icon_name = DEV_APP_ICON_NAME if File.directory?(dev_icon)
        end
      end

      def generate
        FileUtils.mkdir_p(@ios_dir)
        write_dev_info_plist!
        write_dev_entitlements!
        @project = Xcodeproj::Project.new(@xcodeproj_path)

        add_app_target!
        add_build_configurations!
        add_shader_codegen_phase!
        add_prebuilt_cook_verify_phase!
        add_sources!
        add_resources!
        add_frameworks!
        add_linker_settings!

        @project.save
        puts "Generated #{@xcodeproj_path}"
      end

      def purpose
        @purpose
      end

      private

      def dev?
        @purpose == :dev
      end

      # ── identity follows purpose (🎯T252) ───────────────────────────────

      def resolve_purpose(purpose)
        raw = purpose || (ENV['GE_IOS_PURPOSE'].to_s.strip.empty? ? nil : ENV['GE_IOS_PURPOSE'].strip)
        if raw.nil?
          return :store if @signing == :appstore
          raise ArgumentError,
                "development signing does not say what the build is for. Set GE_IOS_PURPOSE=dev for an install " \
                "on your own devices (id #{@store_bundle_id}#{DEV_BUNDLE_SUFFIX}), or GE_IOS_PURPOSE=store for an " \
                "archive or export (id #{@store_bundle_id}). Signing alone cannot tell them apart. If " \
                "GE_IOS_SIGNING=development is only left over in your shell, unset it."
        end
        sym = raw.to_sym
        unless %i[store dev].include?(sym)
          raise ArgumentError, "purpose must be :store or :dev (got #{raw})"
        end
        if sym == :dev && @signing != :development
          raise ArgumentError, "a dev build needs development signing (got #{@signing}); " \
                               "App Store signing cannot install on a developer's devices"
        end
        sym
      end

      # ── dev identity (🎯T252) ───────────────────────────────────────────

      # The game's Info.plist carries a literal CFBundleDisplayName, which an
      # INFOPLIST_KEY_ build setting does not override (that only feeds a
      # generated plist). A development build therefore points INFOPLIST_FILE
      # at a copy of the plist with the name "<name> Dev". The copy is build
      # output: its directory ignores itself.
      # The directory of generated dev-only inputs. It ignores itself.
      def dev_dir
        dir = File.join(@ios_dir, '.ge-dev')
        FileUtils.mkdir_p(dir)
        File.write(File.join(dir, '.gitignore'), "*\n")
        dir
      end

      def write_dev_info_plist!
        @dev_info_plist = nil
        return unless dev?
        # No plist yet means a project that cannot build anyway; leave that
        # failure to Xcode's own message.
        return unless File.file?(@info_plist)
        plist = Xcodeproj::Plist.read_from_path(@info_plist)
        plist['CFBundleDisplayName'] = @display_name
        # wire-icons writes CFBundleIconName=AppIcon literally, and a literal
        # key wins over the one actool merges in. Left alone, the badged set
        # would be compiled but never looked up.
        plist['CFBundleIconName'] = @app_icon_name if plist.key?('CFBundleIconName')
        # Spoken play-test commentary (ge::commentary, debug builds only)
        # listens on the microphone; iOS refuses it without a reason on file.
        # A store build never has this key, or the capture code.
        plist['NSMicrophoneUsageDescription'] ||= DEV_MICROPHONE_USAGE
        @dev_info_plist = File.join(dev_dir, 'Info.plist')
        Xcodeproj::Plist.write_to_path(plist, @dev_info_plist)
      end

      # The entitlements a development build is signed with. The store file
      # claims the store app's universal-link domains, push topic and groups;
      # a `.dev` install claiming them too would fight the store app for them.
      # So a development build is signed with a derived copy that drops
      # DEV_DROPPED_ENTITLEMENTS, or with the game's own `dev_entitlements:`.
      # A store build uses the game's file as it is, whatever it is signed with.
      def write_dev_entitlements!
        @dev_entitlements = nil
        return unless dev?
        if @dev_entitlements_src
          raise ArgumentError, "dev_entitlements file not found: #{@dev_entitlements_src}" unless File.file?(@dev_entitlements_src)
          @dev_entitlements = @dev_entitlements_src
          return
        end
        return unless @entitlements
        raise ArgumentError, "entitlements file not found: #{@entitlements}" unless File.file?(@entitlements)
        plist = Xcodeproj::Plist.read_from_path(@entitlements)
        DEV_DROPPED_ENTITLEMENTS.each { |key| plist.delete(key) }
        @dev_entitlements = File.join(dev_dir, File.basename(@entitlements))
        Xcodeproj::Plist.write_to_path(plist, @dev_entitlements)
      end

      # ── target ──────────────────────────────────────────────────────────

      def add_app_target!
        @app_target = @project.new_target(
          :application,
          @app_name,
          :ios,
          @deployment_target
        )
        # Force the app target's product type bundle ID so Info.plist's
        # $(PRODUCT_BUNDLE_IDENTIFIER) substitution resolves to our value.
        @app_target.build_configurations.each do |config|
          config.build_settings['PRODUCT_BUNDLE_IDENTIFIER'] = @bundle_id
        end
      end

      # ── build settings ──────────────────────────────────────────────────

      def add_build_configurations!
        common_settings = {
          'PRODUCT_NAME' => @app_name,
          'INFOPLIST_FILE' => relative_to_ios(@dev_info_plist || @info_plist),
          **((@dev_entitlements || @entitlements) ?
            { 'CODE_SIGN_ENTITLEMENTS' => relative_to_ios(@dev_entitlements || @entitlements) } : {}),
          'MARKETING_VERSION' => @marketing_version,
          'CURRENT_PROJECT_VERSION' => @build_number,
          'IPHONEOS_DEPLOYMENT_TARGET' => @deployment_target,
          'TARGETED_DEVICE_FAMILY' => @device_family,
          # SUPPORTED_PLATFORMS: distribution defaults to iphoneos only
          # (App Store IPAs don't include simulator slices); dev mode
          # (simulator: true) supports both so the same xcodeproj drives
          # device and sim builds without regenerating.
          'SUPPORTED_PLATFORMS' => @simulator ? 'iphoneos iphonesimulator' : 'iphoneos',

          # Device signing (iphoneos). @signing picks the mode:
          #   :appstore    — Manual + match AppStore profile + Apple Distribution
          #                  (Squz). Release/TestFlight via gym. [[squz-cert-policy]]
          #   :development — Automatic + Apple Development. Installs on a dev's own
          #                  registered devices; build with
          #                  `xcodebuild -allowProvisioningUpdates` so Xcode mints
          #                  the dev cert + Team Provisioning Profile and registers
          #                  connected devices. Per-developer cert, no match.
          **(@signing == :development ?
            {
              'CODE_SIGN_STYLE'                => 'Automatic',
              'DEVELOPMENT_TEAM'               => @team_id,
              'CODE_SIGN_IDENTITY'             => 'Apple Development',
              'PROVISIONING_PROFILE_SPECIFIER' => '',
            } : {
              'CODE_SIGN_STYLE'                => 'Manual',
              'DEVELOPMENT_TEAM'               => @team_id,
              'CODE_SIGN_IDENTITY'             => 'Apple Distribution',
              'PROVISIONING_PROFILE_SPECIFIER' => @signing_profile,
            }),
          # Simulator code-sign settings (both modes): no profile required.
          # Xcode accepts `--` (any identity) for sim and skips entitlements.
          'CODE_SIGN_IDENTITY[sdk=iphonesimulator*]' => '-',
          'CODE_SIGN_STYLE[sdk=iphonesimulator*]' => 'Automatic',
          'PROVISIONING_PROFILE_SPECIFIER[sdk=iphonesimulator*]' => '',

          # Languages
          'CLANG_CXX_LANGUAGE_STANDARD' => 'c++20',
          # 🎯T231 Game C++ / Objective-C++ sees SDL's geometry calls in the
          # frame ge presents (see the header). ge's own sources compiled
          # here (source mode) carry -DGE_BUILDING_ENGINE, which leaves it
          # inert.
          'OTHER_CPLUSPLUSFLAGS' => "$(OTHER_CFLAGS) -include \"$(SRCROOT)/#{File.join(relative_to_ios(@ge_root), 'include/ge/present_sdl_redirect.h')}\"",
          'CLANG_CXX_LIBRARY' => 'libc++',
          'GCC_C_LANGUAGE_STANDARD' => 'c11',
          'SWIFT_VERSION' => '5.0',
          'SWIFT_OPTIMIZATION_LEVEL' => '-Onone',

          # Swift ↔ ObjC bridge for ge::iap (StoreKit 2 backend lives in
          # iap_apple.swift; iap_apple.mm calls it via the bridging header).
          'SWIFT_OBJC_BRIDGING_HEADER' => File.join(relative_to_ios(@ge_root), 'src/iap_apple_bridge.h'),
          'CLANG_ENABLE_MODULES' => 'YES',

          # Headers
          'HEADER_SEARCH_PATHS' => header_search_paths.join(' '),
          'USER_HEADER_SEARCH_PATHS' => '',

          # Preprocessor — single-binary distribution build (GE_DIRECT_ONLY
          # excludes wire/networking; GE_IOS is the platform marker).
          'GCC_PREPROCESSOR_DEFINITIONS' => [
            'ASIO_STANDALONE',
            'GE_IOS',
            'GE_DIRECT_ONLY',
            'SQLITE_ENABLE_SESSION',
            'SQLITE_ENABLE_PREUPDATE_HOOK',
            'SQLITE_ENABLE_DESERIALIZE',
            'BX_CONFIG_DEBUG=0',
            'BIMG_CONFIG_DECODE_ENABLE=0',
            'LUNASVG_BUILD_STATIC',
            'PLUTOVG_BUILD_STATIC',
            *@extra_defines,
          ].join(' '),

          # Library search paths (SDL3 + ge/vendor prebuilt per SDK slice)
          # are set per configuration below: Debug and Release link
          # different cooks (🎯T73.1 / 🎯T73.2).

          # iOS Simulator on Apple Silicon defaults to dual-arch
          # (arm64 + x86_64); ge's sim prebuilts ship arm64 only, so
          # exclude x86_64 here. macOS dev box → arm64 sim arch matches
          # everywhere. Re-enable x86_64 only if ge ever ships a fat sim
          # prebuilt for Intel macOS hosts.
          'EXCLUDED_ARCHS[sdk=iphonesimulator*]' => 'x86_64',

          # Misc Xcode hygiene
          'ASSETCATALOG_COMPILER_APPICON_NAME' => @app_icon_name,
          'ENABLE_GPU_API_VALIDATION' => 'NO',
          'ENABLE_BITCODE' => 'NO',
        }

        @app_target.build_configurations.each do |config|
          config.build_settings.merge!(common_settings)
          config.build_settings['ONLY_ACTIVE_ARCH'] = (config.name == 'Debug') ? 'YES' : 'NO'
          # Keep inherited definitions, and mark Debug as Xcode's own template
          # does (DEBUG=1). Code that must know it is a development build,
          # such as Dropship's environment (src/dropship/internal.h), reads it.
          defs = ['$(inherited)', *common_settings['GCC_PREPROCESSOR_DEFINITIONS'].split(' ')]
          defs << 'DEBUG=1' if config.name == 'Debug'
          # Release TUs see NDEBUG like the cook they link, so headers that
          # gate on it (box2d's B2_ASSERT hook, ge's dev surfaces) agree
          # with the archives.
          defs << 'NDEBUG=1' if config.name != 'Debug'
          config.build_settings['GCC_PREPROCESSOR_DEFINITIONS'] = defs.join(' ')
          # Debug links prebuilt/<slice>-debug (cooked without NDEBUG: app
          # channel, log push, box2d's assert hook), parity with
          # cmake/android-arm64.cmake. Release links the NDEBUG cook.
          suffix = (config.name == 'Debug') ? '-debug' : ''
          %w[ios-arm64 ios-arm64-simulator].each do |slice|
            sdk = (slice == 'ios-arm64') ? 'iphoneos' : 'iphonesimulator'
            config.build_settings["LIBRARY_SEARCH_PATHS[sdk=#{sdk}*]"] = [
              File.join(relative_to_ios(@ge_root), "vendor/sdl3/lib/#{slice}"),
              File.join(relative_to_ios(@ge_root), "prebuilt/#{slice}#{suffix}"),
            ].map { |p| "\"$(SRCROOT)/#{p}\"" }.join(' ')
          end
        end
      end

      def header_search_paths
        ge_rel = relative_to_ios(@ge_root)
        proj_rel = relative_to_ios(@project_root)
        [
          File.join(proj_rel, 'src'),
          File.join(proj_rel, 'include'),
          File.join(proj_rel, 'vendor/include'),   # consumer's vendored headers (harmless if absent)
          File.join(ge_rel, 'include'),
          File.join(ge_rel, 'vendor/include'),
          # Header-only deps + SDL3 stack — lifted from their submodules
          # into ge/headers/ so consumer CI doesn't need recursive
          # submodule init (T71 follow-up; original T71 missed these).
          # `vendor/sdl3/include` still on the path because it holds the
          # checked-in SDL3_image / SDL3_ttf header subdirs (siblings to
          # the prebuilt static libs under vendor/sdl3/lib/).
          File.join(ge_rel, 'headers/spdlog/include'),
          File.join(ge_rel, 'headers/asio/include'),
          File.join(ge_rel, 'headers/sdl3/include'),
          File.join(ge_rel, 'vendor/sdl3/include'),
          # Vendor prebuilts (T71): public headers lifted from each
          # vendor submodule into ge/headers/<vendor>/include/. The
          # lifted tree means consumer CI doesn't need to recurse-init
          # ge's submodules to compile.
          # T38: bx/bimg/bgfx header paths dropped (sokol_gfx is the
          # rendering backend now; vendor/github.com/floooh/sokol is on
          # the path below as a single-header drop-in).
          File.join(ge_rel, 'headers/liteparser/include'),
          File.join(ge_rel, 'headers/lunasvg/include'),
          File.join(ge_rel, 'headers/plutovg/include'),
          File.join(ge_rel, 'headers/box2d/include'),
          # T38: sokol_gfx.h + sokol-shdc-generated ge_sprite.h + the
          # consumer's own sokol-shdc-generated app shader headers.
          # Both shader output dirs are populated by the Compile Sokol
          # Shaders build phase (see add_shader_codegen_phase!).
          File.join(ge_rel, 'vendor/github.com/floooh/sokol'),
          File.join(ge_rel, 'build/ge/shaders'),
          File.join(proj_rel, 'build/shaders'),
        ].map { |p| "\"$(SRCROOT)/#{p}\"" }
      end

      # ── sources ─────────────────────────────────────────────────────────

      def add_sources!
        # Game sources — consumer's own .cpp / .mm files.
        @game_sources_abs.each do |path|
          add_source_file(path, vendor: false)
        end

        # ge engine sources. In release/CI mode this is just the Swift bridge;
        # libge.a supplies the C++ engine. In source mode, compile the same
        # direct iOS source list tools/prebuild.sh uses, but keep vendor libs
        # prebuilt.
        ge_source_rels.each do |rel|
          add_source_file(File.join(@ge_root, rel), vendor: false)
        end
      end

      def ge_source_rels
        return GE_DIRECT_SOURCES if @engine_mode == :prebuilt

        manifest = File.join(@ge_root, 'tools/ge-sources.mk')
        raise "ge source manifest missing: #{manifest}" unless File.exist?(manifest)

        out = `make -s -f #{Shellwords.escape(manifest)} print-direct-ios`
        raise "failed to read ge direct iOS sources from #{manifest}" unless $?.success?

        GE_DIRECT_SOURCES + out.lines.map(&:strip).reject(&:empty?)
      end

      # xcodeproj's `add_file_references(refs, compiler_flags)` takes a
      # string for `compiler_flags` (NOT a hash). Passing a hash silently
      # stores it as the value of COMPILER_FLAGS — Xcode then chokes
      # opening the project with "-[__NSDictionaryM length]:
      # unrecognized selector". This wrapper centralises the
      # path → file_ref → build-file linkage and applies COMPILER_FLAGS
      # correctly by mutating the build_file's `settings` hash directly.
      def add_source_file(abs_path, vendor:)
        file_ref = file_ref_for(abs_path)
        build_file = @app_target.source_build_phase.add_file_reference(file_ref, true)
        flags = compiler_flags_for(abs_path, vendor: vendor)
        build_file.settings = { 'COMPILER_FLAGS' => flags } unless flags.empty?
      end

      def compiler_flags_for(path, vendor:)
        # Silence vendor-code warnings — they're not ours to fix. Today
        # only sqlpipe.cpp (vendor/src/sqlpipe.cpp) passes vendor: true;
        # other vendor C/C++ libs are linked from ge/prebuilt/ios-arm64/.
        return '-Wno-everything' if vendor
        # 🎯T231 ge's own sources call the real SDL (present_sdl_redirect.h).
        return '-DGE_BUILDING_ENGINE' if File.expand_path(path).start_with?(File.expand_path(@ge_root) + '/')
        ''
      end

      # ── resources ───────────────────────────────────────────────────────

      # Bundles consumer-declared resources into the app, preserving each
      # resource's project-relative path inside the .app/ bundle. A consumer
      # declaration of "data/menu" lands at ".app/data/menu/...", matching
      # how ge::resource("data/menu/x.png") resolves at runtime.
      #
      # Mechanics: Xcode's standard "Copy Bundle Resources" phase copies
      # each file keyed by basename — so a single phase can't preserve
      # subpaths. Instead, this method walks each resource directory and
      # creates one PBXCopyFilesBuildPhase per unique relative parent
      # directory, with dst_subfolder_spec = 7 (Resources, which on iOS
      # resolves to the .app bundle root) and dst_path = <rel parent>.
      # Top-level files (those whose parent is the project root) keep
      # going through the regular Resources phase.
      #
      # This mirrors what CMake's MACOSX_PACKAGE_LOCATION property did in
      # the pre-T35 build, so consumers migrating from CMake see identical
      # bundle layout from identical declarations. T72 retired this
      # contract after the basename-flattening regression broke
      # multimaze2's TestFlight 3.0.0 ship.
      def add_resources!
        # Info.plist is referenced via INFOPLIST_FILE setting, NOT as a
        # resource. Skip it here.

        # Assets.xcassets (app-icon catalog from `make ge/app-icons`).
        # Stays in the regular Resources phase — Xcode treats .xcassets
        # specially (asset-catalog compilation), and the bundle output
        # path is determined by the catalog itself.
        if File.exist?(@assets_xcassets)
          ref = file_ref_for(@assets_xcassets)
          @app_target.add_resources([ref])
        end

        # Game resources — each entry is a path relative to project root.
        @resources.each do |rel|
          abs = File.expand_path(rel, @project_root)
          if File.directory?(abs)
            add_resource_directory!(abs)
          elsif File.file?(abs)
            add_resource_file!(abs)
          else
            warn "resource not found: #{abs}"
          end
        end

        # 🎯T86: on simulator (dev) builds, bundle StoreKit.storekit if the
        # consumer has one. Its mere presence in the bundle makes ge::iap's
        # auto-mode resolve to "stub" (T74) — in-memory entitlements, zero
        # StoreKit calls, so no App Store login dialogue during sim
        # iteration. Distribution/device builds (@simulator false) don't
        # bundle it and stay on the real platform StoreKit backend.
        #
        # NB: this only triggers stub, which does not read the file's
        # contents. Full LocalStore (SKTestSession against the .storekit's
        # fake products) is deferred — see 🎯T85: StoreKitTest transitively
        # requires XCTest, which can't load in a plain (non-XCTest) app
        # process, so SKTestSession isn't viable here yet.
        if @simulator && File.exist?(@storekit_config)
          @app_target.add_resources([file_ref_for(@storekit_config)])
        end
      end

      # Walks abs_dir recursively and places each file at its
      # project-relative path in the bundle.
      def add_resource_directory!(abs_dir)
        Pathname.new(abs_dir).find do |path|
          next if path.directory?
          add_resource_file!(path.to_s)
        end
      end

      # Adds a single file at its project-relative path. Files at the
      # project root go through the standard Resources phase; files
      # nested under one or more directories go through a per-directory
      # Copy Files phase with dst_path matching the relative parent.
      def add_resource_file!(abs_path)
        rel = Pathname.new(File.expand_path(abs_path))
          .relative_path_from(Pathname.new(@project_root))
          .to_s
        rel_parent = File.dirname(rel)
        file_ref = file_ref_for(abs_path)
        if rel_parent == '.' || rel_parent.empty?
          @app_target.add_resources([file_ref])
        else
          phase = copy_files_phase_for(rel_parent)
          phase.add_file_reference(file_ref, true)
        end
      end

      # Lazily creates (and memoises) one Copy Files build phase per
      # unique destination subpath. dst_subfolder_spec '7' = Resources;
      # on iOS that resolves to the .app bundle root, so dst_path is
      # interpreted relative to .app/.
      def copy_files_phase_for(dst_path)
        @copy_files_phases ||= {}
        @copy_files_phases[dst_path] ||= begin
          phase = @app_target.new_copy_files_build_phase("Copy Resources (#{dst_path})")
          phase.dst_path = dst_path
          phase.dst_subfolder_spec = '7'
          phase
        end
      end

      # ── frameworks + linker ─────────────────────────────────────────────

      def add_frameworks!
        # Xcodeproj's new_target(:application, ..., :ios, ...) already
        # adds Foundation.framework into the iOS group + frameworks build
        # phase. Compute the already-linked set and skip duplicates.
        already_linked = @app_target.frameworks_build_phase.file_display_names.to_set
        FRAMEWORKS.each do |name|
          file_name = "#{name}.framework"
          next if already_linked.include?(file_name)
          ref = @project.frameworks_group.new_reference("System/Library/Frameworks/#{file_name}")
          ref.source_tree = 'SDKROOT'
          @app_target.frameworks_build_phase.add_file_reference(ref)
        end
      end

      def add_linker_settings!
        # Linker flags for the prebuilt SDL3 + ancillary libs that don't
        # compile from source.
        libs = @engine_mode == :source ? LINKER_LIBS.reject { |l| l == 'ge' } : LINKER_LIBS
        flags = libs.map { |l| "-l#{l}" } + ['-lobjc']
        @app_target.build_configurations.each do |config|
          existing = config.build_settings['OTHER_LDFLAGS'] || ''
          config.build_settings['OTHER_LDFLAGS'] = (existing.split + flags).join(' ')
        end
      end

      # ── shader codegen (T38) ───────────────────────────────────────────
      #
      # sokol-shdc invocation: takes annotated GLSL (.glsl with @vs/@fs/
      # @program blocks) and emits one C header per program with embedded
      # MSL+GLSL bytecode for every backend listed in `-l`. The header
      # gets #included by ge::sprite / consumer renderers via the
      # build/{ge,}/shaders include paths added in header_search_paths.
      #
      # We add this as a script build phase that runs BEFORE Compile
      # Sources so the headers exist when src/sprite.cpp + consumer's
      # Renderer.cpp compile.
      #
      # ge's own internal shaders (only ge_sprite.h post-T38) get codegen'd
      # into build/ge/shaders/. The consumer's shaders (e.g. tiltbuggy's
      # simple.glsl) get codegen'd into build/shaders/.
      def add_shader_codegen_phase!
        ge_rel = relative_to_ios(@ge_root)
        proj_rel = relative_to_ios(@project_root)
        shdc_path = File.join(ge_rel, 'vendor/github.com/floooh/sokol-tools-bin/bin/osx_arm64/sokol-shdc')
        ge_shader_src_dir = File.join(ge_rel, 'src/render/shaders')
        ge_shader_out_dir = File.join(ge_rel, 'build/ge/shaders')
        app_shader_src_dir = File.join(proj_rel, 'shaders')        # consumer's shaders/ dir
        app_shader_out_dir = File.join(proj_rel, 'build/shaders')  # matches Module.mk + header_search_paths

        script = <<~SH
          set -euo pipefail
          SHDC="${SRCROOT}/#{shdc_path}"
          if [ ! -x "$SHDC" ]; then
            echo "error: sokol-shdc not found or not executable at $SHDC" >&2
            echo "  run: git submodule update --init vendor/github.com/floooh/sokol-tools-bin" >&2
            exit 1
          fi
          # metal_sim (🎯T84): the iOS Simulator reports SG_BACKEND_METAL_SIMULATOR;
          # without a metal_sim slot the generated shader_desc returns NULL there
          # and sg_make_shader aborts. Keep in sync with Module.mk's
          # ge/SOKOL_SHDC_LANGS and tools/prebuild.sh.
          LANGS="metal_macos:metal_ios:metal_sim:glsl300es"

          # ge engine shaders → build/ge/shaders/
          GE_SRC="${SRCROOT}/#{ge_shader_src_dir}"
          GE_OUT="${SRCROOT}/#{ge_shader_out_dir}"
          mkdir -p "$GE_OUT"
          for glsl in "$GE_SRC"/*.glsl; do
            [ -e "$glsl" ] || continue
            name="$(basename "$glsl" .glsl)"
            out="$GE_OUT/$name.h"
            if [ ! -e "$out" ] || [ "$glsl" -nt "$out" ]; then
              echo "sokol-shdc: $name (ge)"
              "$SHDC" -i "$glsl" -o "$out" -l "$LANGS" -f sokol
            fi
          done

          # Consumer app shaders → build/shaders/
          APP_SRC="${SRCROOT}/#{app_shader_src_dir}"
          APP_OUT="${SRCROOT}/#{app_shader_out_dir}"
          if [ -d "$APP_SRC" ]; then
            mkdir -p "$APP_OUT"
            for glsl in "$APP_SRC"/*.glsl; do
              [ -e "$glsl" ] || continue
              name="$(basename "$glsl" .glsl)"
              out="$APP_OUT/$name.h"
              if [ ! -e "$out" ] || [ "$glsl" -nt "$out" ]; then
                echo "sokol-shdc: $name (app)"
                "$SHDC" -i "$glsl" -o "$out" -l "$LANGS" -f sokol
              fi
            done
          fi
        SH

        phase = @app_target.new_shell_script_build_phase('Compile Sokol Shaders')
        phase.shell_script = script
        phase.shell_path = '/bin/bash'
        # Move it to be the first phase so generated headers exist before
        # Compile Sources runs. (Verify-cook phase unshifts after this and
        # ends up first — cook before shaders before compile.)
        @app_target.build_phases.delete(phase)
        @app_target.build_phases.unshift(phase)
      end

      # Cook-then-verify gate for iOS (parity with cmake/android-arm64.cmake).
      #
      # First build phase of every generated project. It makes a raw
      # `xcodebuild` (no prior `make ge/ios`) work on a tree that has never
      # cooked (🎯T192): it runs tools/ensure-prebuilt.sh and tools/ensure-sdl.sh
      # for the slice being built, exactly as the Module.mk `ge/ios*` targets
      # do, and only then runs the hard co-cook gate -- every prebuilt .a must
      # match prebuilt/<platform>/cook.json from a single full cook. Both
      # ensure scripts fast-exit when the tree is already fresh, so a build
      # after `make ge/ios` pays only the freshness check.
      #
      # GE_SKIP_ENSURE_PREBUILT=1 (the same opt-out Module.mk honours, and
      # equally visible in the build log) skips the cook and leaves only the
      # gate: a stale or absent cook then fails it, naming the command to run.
      def add_prebuilt_cook_verify_phase!
        ge_rel = relative_to_ios(@ge_root)
        script = <<~SH
          set -euo pipefail
          GE_ROOT="${SRCROOT}/#{ge_rel}"
          VERIFY="${GE_ROOT}/tools/verify-cook.py"
          ENSURE="${GE_ROOT}/tools/ensure-prebuilt.sh"
          ENSURE_SDL="${GE_ROOT}/tools/ensure-sdl.sh"
          for f in "$VERIFY" "$ENSURE" "$ENSURE_SDL"; do
            if [ ! -f "$f" ]; then
              echo "error: missing $f (is the ge checkout complete?)" >&2
              exit 1
            fi
          done
          # PLATFORM_NAME is iphoneos | iphonesimulator (set by Xcode).
          case "${PLATFORM_NAME:-}" in
            iphonesimulator) KEY=ios-arm64-simulator ;;
            iphoneos|*)      KEY=ios-arm64 ;;
          esac
          # Debug links the -debug cook (LIBRARY_SEARCH_PATHS above);
          # Release the NDEBUG cook. SDL has one tree per slice.
          if [ "${CONFIGURATION:-}" = "Debug" ]; then
            COOK_ARGS=(--debug "$KEY")
            PREBUILT="${GE_ROOT}/prebuilt/${KEY}-debug"
          else
            COOK_ARGS=("$KEY")
            PREBUILT="${GE_ROOT}/prebuilt/${KEY}"
          fi

          if [ "${GE_SKIP_ENSURE_PREBUILT:-}" = "1" ]; then
            # As on Android: a release must come from the cook this build
            # makes, never from whatever tree happens to be there.
            if [ "${CONFIGURATION:-}" != "Debug" ]; then
              echo "error: GE_SKIP_ENSURE_PREBUILT=1 is set for a ${CONFIGURATION} build." >&2
              echo "  A release build cooks its own NDEBUG tree; unset it." >&2
              exit 1
            fi
            echo "ge: GE_SKIP_ENSURE_PREBUILT=1 — not cooking ${KEY}; verifying only"
          else
            # Xcode exports every build setting to this phase. These three
            # steer clang away from the explicit flags prebuild.sh passes.
            # GE_PREBUILD_DEBUG would cook the debug tree; COOK_ARGS chooses.
            CLEAN_ENV=(env -u SDKROOT -u IPHONEOS_DEPLOYMENT_TARGET -u MACOSX_DEPLOYMENT_TARGET -u GE_PREBUILD_DEBUG)
            echo "ge: ensuring prebuilt cook for ${PREBUILT} (cooks only when stale)…"
            if ! "${CLEAN_ENV[@]}" "$ENSURE" "${COOK_ARGS[@]}"; then
              echo "error: could not cook ${PREBUILT}." >&2
              echo "  Run it by hand to see the full output:" >&2
              echo "    ${ENSURE} ${COOK_ARGS[*]}" >&2
              exit 1
            fi
            if ! "${CLEAN_ENV[@]}" "$ENSURE_SDL" "$KEY"; then
              echo "error: could not cook ${GE_ROOT}/vendor/sdl3/lib/${KEY}." >&2
              echo "  Run it by hand to see the full output:" >&2
              echo "    ${ENSURE_SDL} ${KEY}" >&2
              exit 1
            fi
          fi

          echo "ge: verifying prebuilt cook for ${KEY}…"
          if ! python3 "$VERIFY" "$PREBUILT"; then
            echo "error: ${PREBUILT} is not a valid cook." >&2
            echo "  Cook it with:  ${ENSURE} ${COOK_ARGS[*]}" >&2
            exit 1
          fi

          # A non-Debug configuration must link the NDEBUG cook: no spyder app
          # channel, dial-in, self-updater or store test switch in libge.a.
          # This is the iOS counterpart of the Android release-clean check,
          # and it runs for every Release build and archive.
          if [ "${CONFIGURATION:-}" != "Debug" ]; then
            DEV_MARKERS='SPYDER_APP_CHANNEL|SPYDER_DIAL|SPYDER_KEY|spyder app-channel peer|appchannel: dialing spyder|GE_IAP_MODE|GE_BUNDLE_ID|build_chunk|review_step|AVSpeechSynthesizer|commentary_heard|mic_speech|NOT HEARD: '
            if LC_ALL=C grep -aqE "$DEV_MARKERS" "${PREBUILT}/libge.a"; then
              echo "error: ${PREBUILT}/libge.a carries development code (${DEV_MARKERS})." >&2
              echo "  A ${CONFIGURATION} build needs the NDEBUG cook: ${ENSURE} ${KEY}" >&2
              exit 1
            fi
          fi
        SH

        phase = @app_target.new_shell_script_build_phase('Verify prebuilt cook')
        phase.shell_script = script
        phase.shell_path = '/bin/bash'
        # Always run (no dependency analysis) — a hand-copied .a must fail.
        phase.always_out_of_date = '1' if phase.respond_to?(:always_out_of_date=)
        @app_target.build_phases.delete(phase)
        @app_target.build_phases.unshift(phase)
      end

      # ── path helpers ────────────────────────────────────────────────────

      # Return path relative to the .xcodeproj's parent dir (ios/). Used
      # for the SRCROOT-relative paths in build settings and file refs.
      def relative_to_ios(abs_path)
        Pathname.new(File.expand_path(abs_path))
          .relative_path_from(Pathname.new(File.expand_path(@ios_dir)))
          .to_s
      end

      def file_ref_for(abs_path)
        rel = relative_to_ios(abs_path)
        ref = @project.main_group.new_reference(rel)
        ref.source_tree = 'SOURCE_ROOT'
        ref.path = rel
        ref
      end
    end
  end
end
