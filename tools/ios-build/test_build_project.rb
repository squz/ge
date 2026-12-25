#!/usr/bin/env ruby
# Regression test for ge/tools/ios-build/build_project.rb resource
# bundling (T72). Verifies that a declared resource directory `a/b/c`
# lands at `.app/a/b/c/` rather than `.app/c/` (the basename-flatten
# regression that broke multimaze2's TestFlight 3.0.0 ship).
#
# Run: `bundle exec ruby tools/ios-build/test_build_project.rb`

require 'minitest/autorun'
require 'tmpdir'
require 'fileutils'
require 'pathname'
require 'open3'

require_relative 'build_project'

class BuildProjectTest < Minitest::Test
  def setup
    @tmp = Dir.mktmpdir('ge-build-project-test-')
    @project_root = @tmp
    @ios_dir = File.join(@tmp, 'ios')
    @ge_root = File.join(@tmp, 'ge')
    FileUtils.mkdir_p(@ios_dir)
    FileUtils.mkdir_p(@ge_root)

    # Bare source file so the builder has something to compile.
    @src = File.join(@tmp, 'src', 'main.cpp')
    FileUtils.mkdir_p(File.dirname(@src))
    File.write(@src, "// stub\n")

    # Stub Swift bridging header location referenced by build settings.
    FileUtils.mkdir_p(File.join(@ge_root, 'src'))
    File.write(File.join(@ge_root, 'src/iap_apple_bridge.h'), "// stub\n")

    # Stub Swift source referenced by GE_DIRECT_SOURCES.
    File.write(File.join(@ge_root, 'src/iap_apple.swift'), "// stub\n")

    FileUtils.mkdir_p(File.join(@ge_root, 'tools'))
    File.write(
      File.join(@ge_root, 'tools/ge-sources.mk'),
      "print-direct-ios:\n\t@printf '%s\\n' src/debug.cpp src/SessionHost.mm vendor/src/sqlpipe.cpp\n"
    )
    %w[src/debug.cpp src/SessionHost.mm vendor/src/sqlpipe.cpp].each do |rel|
      abs = File.join(@ge_root, rel)
      FileUtils.mkdir_p(File.dirname(abs))
      File.write(abs, "// stub\n")
    end

    ENV['APPLE_TEAM_ID'] ||= 'TESTTEAMID'
  end

  def teardown
    FileUtils.remove_entry(@tmp) if @tmp && File.directory?(@tmp)
  end

  def make_resource(rel)
    abs = File.join(@project_root, rel)
    FileUtils.mkdir_p(File.dirname(abs))
    File.write(abs, "stub\n")
    abs
  end

  def build(resources:, engine_mode: :prebuilt, signing: nil, **extra)
    GE::IOS::ProjectBuilder.new(
      app_name: 'TestApp',
      bundle_id: 'com.example.testapp',
      marketing_version: '0.1.0',
      build_number: '1',
      game_sources: [@src],
      ios_dir: @ios_dir,
      project_root: @project_root,
      ge_root: @ge_root,
      resources: resources,
      engine_mode: engine_mode,
      signing: signing,
      **extra,
    ).generate

    name = ENV['GE_IOS_XCODEPROJ'].to_s.empty? ? 'TestApp.xcodeproj' : ENV['GE_IOS_XCODEPROJ']
    Xcodeproj::Project.open(File.join(@ios_dir, extra[:xcodeproj] || name))
  end

  # Build settings for the app target's first build configuration (signing
  # settings are shared across Debug/Release, so either config carries them).
  def app_build_settings(project)
    project.targets.first.build_configurations.first.build_settings
  end

  def source_phase_paths(project)
    target = project.targets.first
    target.source_build_phase.files.map { |bf| bf.file_ref.path }
  end

  def copy_files_phases(project)
    target = project.targets.first
    target.copy_files_build_phases
  end

  def resources_phase_files(project)
    target = project.targets.first
    target.resources_build_phase.files.map { |bf| bf.file_ref.path }
  end

  # Declared `data/menu` directory lands at `.app/data/menu/...`, not
  # `.app/menu/`. This is the exact regression that broke multimaze2.
  def test_nested_directory_preserves_full_relative_path
    make_resource('data/menu/btn.png')
    make_resource('data/menu/icons/play.png')
    project = build(resources: ['data/menu'])

    phases = copy_files_phases(project)
    by_dst = phases.each_with_object({}) { |p, h| h[p.dst_path] = p }

    assert by_dst.key?('data/menu'), "expected Copy Files phase with dst_path 'data/menu', got: #{by_dst.keys.inspect}"
    assert by_dst.key?('data/menu/icons'), "expected Copy Files phase with dst_path 'data/menu/icons', got: #{by_dst.keys.inspect}"

    assert_equal '7', by_dst['data/menu'].dst_subfolder_spec, "dst_subfolder_spec should be 7 (Resources)"
    assert_equal '7', by_dst['data/menu/icons'].dst_subfolder_spec

    files_at_data_menu = by_dst['data/menu'].files.map { |bf| File.basename(bf.file_ref.path) }
    assert_includes files_at_data_menu, 'btn.png'

    files_at_data_menu_icons = by_dst['data/menu/icons'].files.map { |bf| File.basename(bf.file_ref.path) }
    assert_includes files_at_data_menu_icons, 'play.png'
  end

  # Deeply nested declaration like ge's own `shaders/metal`.
  def test_deeply_nested_directory
    make_resource('shaders/metal/vs_sprite.bin')
    make_resource('shaders/metal/fs_sprite.bin')
    project = build(resources: ['shaders/metal'])

    by_dst = copy_files_phases(project).each_with_object({}) { |p, h| h[p.dst_path] = p }
    assert by_dst.key?('shaders/metal'),
           "expected Copy Files phase with dst_path 'shaders/metal', got: #{by_dst.keys.inspect}"

    files = by_dst['shaders/metal'].files.map { |bf| File.basename(bf.file_ref.path) }
    assert_includes files, 'vs_sprite.bin'
    assert_includes files, 'fs_sprite.bin'
  end

  # Top-level file (project-root, no subdirectory) goes through the
  # standard Resources phase — no Copy Files phase needed. File-ref
  # paths are recorded relative to the .xcodeproj's parent dir (ios/),
  # so the file ref ends up as "../top.txt"; what matters is that the
  # phase is the Resources phase and no Copy Files phase was created.
  def test_top_level_file_uses_standard_resources_phase
    make_resource('top.txt')
    project = build(resources: ['top.txt'])

    paths = resources_phase_files(project)
    assert_includes paths, '../top.txt',
      "top-level file should be in standard Resources phase, got: #{paths.inspect}"

    by_dst = copy_files_phases(project).each_with_object({}) { |p, h| h[p.dst_path] = p }
    refute by_dst.key?('.'), "top-level file should NOT create a Copy Files phase"
    refute by_dst.key?(''), "top-level file should NOT create a Copy Files phase"
  end

  # File entry inside a subdirectory (e.g. `data/atlas.png`) lands at
  # `.app/data/atlas.png`, not `.app/atlas.png`.
  def test_file_in_subdirectory
    make_resource('data/atlas.png')
    project = build(resources: ['data/atlas.png'])

    by_dst = copy_files_phases(project).each_with_object({}) { |p, h| h[p.dst_path] = p }
    assert by_dst.key?('data'), "expected Copy Files phase with dst_path 'data', got: #{by_dst.keys.inspect}"
    files = by_dst['data'].files.map { |bf| File.basename(bf.file_ref.path) }
    assert_includes files, 'atlas.png'
  end

  # Multiple declarations sharing a parent directory reuse one phase
  # rather than creating duplicates.
  def test_phases_are_memoised_per_parent
    make_resource('data/atlas.png')
    make_resource('data/quadrants.png')
    project = build(resources: ['data/atlas.png', 'data/quadrants.png'])

    data_phases = copy_files_phases(project).select { |p| p.dst_path == 'data' }
    assert_equal 1, data_phases.size, "expected exactly one Copy Files phase for 'data'"
    files = data_phases.first.files.map { |bf| File.basename(bf.file_ref.path) }
    assert_includes files, 'atlas.png'
    assert_includes files, 'quadrants.png'
  end

  # ── 🎯T79: sokol-shdc shader-codegen script phase ────────────────────
  #
  # The shader codegen runs as a shell-script build phase that fires
  # BEFORE Compile Sources. It invokes vendor/.../sokol-shdc on every
  # .glsl in ge's src/render/shaders/ + the consumer's shaders/ dir,
  # producing .h headers under build/{ge,}/shaders/.
  #
  # A bug in this phase (wrong relative path, missing call, wrong shell)
  # makes EVERY iOS consumer build fail at compile time with
  # "sokol_gfx.h not found" or "<shader>.h not found". The previous
  # version of these tests asserted on xcodeproj structure but not the
  # script content, so the path off-by-one in the initial T79 fix
  # ("proj_rel/../shaders" instead of "proj_rel/shaders") passed all
  # tests and would have shipped broken if not caught by review.

  def shader_codegen_phase(project)
    target = project.targets.first
    target.shell_script_build_phases.find { |p| p.name == 'Compile Sokol Shaders' }
  end

  # The phase exists and fires before Compile Sources (otherwise the
  # generated headers don't exist when src/sprite.cpp tries to #include
  # them).
  def test_shader_codegen_phase_present_and_first
    project = build(resources: [])
    phase = shader_codegen_phase(project)
    refute_nil phase, "expected a 'Compile Sokol Shaders' script build phase"

    target = project.targets.first
    sources_phase = target.source_build_phase
    refute_nil sources_phase, "expected a Compile Sources phase"

    shader_idx  = target.build_phases.index(phase)
    sources_idx = target.build_phases.index(sources_phase)
    assert shader_idx < sources_idx,
      "shader codegen must run BEFORE Compile Sources, " \
      "got shader at index #{shader_idx}, sources at #{sources_idx}"
  end

  # Script content sanity. Catches the relative-path family of bugs:
  # consumer shaders must resolve to ../shaders/ relative to ios/
  # (matching the documented convention where ios/ sits one level
  # inside project_root), NOT ../../shaders/ or similar.
  def test_shader_codegen_paths_match_layout_convention
    project = build(resources: [])
    phase = shader_codegen_phase(project)
    script = phase.shell_script

    # ge engine shaders: resolved relative to ge_root.
    # @ge_root sits at <tmp>/ge; @ios_dir at <tmp>/ios; so ge_rel is
    # "../ge" and we expect "../ge/src/render/shaders" in the script.
    assert_match %r{\$\{SRCROOT\}/\.\./ge/src/render/shaders\b}, script,
      "ge engine shader source path should be ../ge/src/render/shaders, " \
      "got script:\n#{script}"
    assert_match %r{\$\{SRCROOT\}/\.\./ge/build/ge/shaders\b}, script,
      "ge engine shader output path should be ../ge/build/ge/shaders"

    # Consumer app shaders: resolved relative to project_root, which by
    # convention is one level above ios_dir. So the path from ios/ is
    # exactly "../shaders" (NOT "../../shaders" — the off-by-one bug).
    assert_match %r{\$\{SRCROOT\}/\.\./shaders\b}, script,
      "consumer shader source path should be ../shaders, got script:\n#{script}"
    refute_match %r{\$\{SRCROOT\}/\.\./\.\./shaders\b}, script,
      "consumer shader source path must NOT have an extra ../ " \
      "(symptom of computing proj_rel from the wrong base)"
    assert_match %r{\$\{SRCROOT\}/\.\./build/shaders\b}, script,
      "consumer shader output path should be ../build/shaders"
    refute_match %r{\$\{SRCROOT\}/\.\./\.\./build/shaders\b}, script,
      "consumer shader output path must NOT have an extra ../"
  end

  # The script must invoke sokol-shdc, pass it a -l language set that
  # covers every backend SokolContext targets (Metal on macOS + iOS,
  # GLES3 on Android), and emit the sokol-format header.
  def test_shader_codegen_invokes_sokol_shdc_with_correct_backends
    project = build(resources: [])
    script = shader_codegen_phase(project).shell_script

    assert_match %r{sokol-tools-bin/bin/osx_arm64/sokol-shdc}, script,
      "must reference the vendored sokol-shdc binary path"
    assert_match %r{metal_macos:metal_ios:metal_sim:glsl300es}, script,
      "must emit headers for Metal (macOS + iOS device + iOS simulator) and GLES3 (Android); metal_sim is required (🎯T84) or sg_make_shader aborts on the simulator"
    assert_match %r{-f sokol\b}, script,
      "must use the sokol header format (-f sokol)"
  end

  # The header-search-paths must let the C++ #include the generated
  # shader headers without a relative prefix — i.e. both the ge engine
  # shader output dir AND the consumer app shader output dir must be on
  # the include path. Symmetrical to the script paths above.
  # Xcodeproj stores build_settings as either a string or array of
  # strings depending on the setting. Normalise to a single string for
  # regex matching.
  def setting_str(config, key)
    v = config.build_settings[key]
    return '' if v.nil?
    v.is_a?(Array) ? v.join(' ') : v
  end

  def test_header_search_paths_include_generated_shader_dirs
    project = build(resources: [])
    target = project.targets.first
    paths = setting_str(target.build_configurations.first, 'HEADER_SEARCH_PATHS')
    refute_empty paths, "expected HEADER_SEARCH_PATHS to be set"

    assert_match %r{\$\(SRCROOT\)/\.\./ge/build/ge/shaders}, paths,
      "ge engine shader output dir must be on the include path"
    assert_match %r{\$\(SRCROOT\)/\.\./build/shaders}, paths,
      "consumer app shader output dir must be on the include path"
    assert_match %r{\$\(SRCROOT\)/\.\./ge/vendor/github\.com/floooh/sokol}, paths,
      "sokol_gfx.h vendor dir must be on the include path"
    # Consumer vendor/include (e.g. yourworld2's dr_mp3.h) — harmless if absent.
    assert_match %r{\$\(SRCROOT\)/\.\./vendor/include}, paths,
      "consumer vendor/include must be on the header search path"
  end

  # bgfx/bx/bimg are gone post-T38; the generated xcodeproj must not
  # link them or put their headers on the include path.
  def test_no_bgfx_in_linker_or_includes
    project = build(resources: [])
    target = project.targets.first
    config = target.build_configurations.first

    ldflags = setting_str(config, 'OTHER_LDFLAGS')
    refute_match(/\-lbgfx\b/, ldflags, "bgfx should not be linked post-T38")
    refute_match(/\-lbx\b/,   ldflags, "bx should not be linked post-T38")
    refute_match(/\-lbimg\b/, ldflags, "bimg should not be linked post-T38")

    paths = setting_str(config, 'HEADER_SEARCH_PATHS')
    refute_match(%r{headers/bgfx/include}, paths, "bgfx headers should not be on the include path")
    refute_match(%r{headers/bx/include},   paths, "bx headers should not be on the include path")
    refute_match(%r{headers/bimg/include}, paths, "bimg headers should not be on the include path")
  end

  def test_prebuilt_engine_mode_links_libge_and_only_direct_swift_source
    project = build(resources: [], engine_mode: :prebuilt)
    target = project.targets.first
    config = target.build_configurations.first

    assert_match(/\-lge\b/, setting_str(config, 'OTHER_LDFLAGS'))
    paths = source_phase_paths(project)
    assert_includes paths, '../ge/src/iap_apple.swift'
    refute_includes paths, '../ge/src/debug.cpp'
  end

  def test_prebuilt_cook_verify_phase_is_first_and_checks_cook_json
    project = build(resources: [], engine_mode: :prebuilt)
    target = project.targets.first
    first = target.build_phases.first
    assert_equal 'PBXShellScriptBuildPhase', first.isa
    assert_equal 'Verify prebuilt cook', first.name
    script = first.shell_script
    assert_match(/verify-cook\.py/, script)
    assert_match(/ios-arm64-simulator/, script)
    assert_match(/ios-arm64/, script)
    assert_match(/PLATFORM_NAME/, script)
  end

  # 🎯T192: a raw xcodebuild on a never-cooked tree must cook, not just verify.
  def test_prebuilt_cook_phase_cooks_before_it_verifies
    project = build(resources: [], engine_mode: :prebuilt)
    script = project.targets.first.build_phases.first.shell_script
    ensure_at = script.index('"$ENSURE" "${COOK_ARGS[@]}"')
    # Debug cooks and links the -debug tree; Release the NDEBUG one.
    assert_match(/COOK_ARGS=\(--debug "\$KEY"\)/, script)
    assert_match(/COOK_ARGS=\("\$KEY"\)/, script)
    sdl_at = script.index('"$ENSURE_SDL" "$KEY"')
    verify_at = script.index('python3 "$VERIFY"')
    refute_nil ensure_at, 'phase must run ensure-prebuilt.sh for the slice being built'
    refute_nil sdl_at, 'phase must run ensure-sdl.sh for the slice being built'
    refute_nil verify_at
    assert_operator ensure_at, :<, verify_at
    assert_operator sdl_at, :<, verify_at
    assert_match(/GE_SKIP_ENSURE_PREBUILT/, script, 'the opt-out must exist')
    assert_match(/GE_SKIP_ENSURE_PREBUILT=1 — not cooking/, script, 'and be visible in the log')
    assert_match(/ENSURE="[^"]*ensure-prebuilt\.sh"/, script)
    assert_match(/Cook it with:\s+\$\{ENSURE\} \$\{COOK_ARGS\[\*\]\}/, script,
                 'a failed gate must name ensure-prebuilt.sh and the exact command')
  end

  # Debug links the -debug cook with no NDEBUG; every other configuration
  # links the NDEBUG cook and compiles with NDEBUG, per SDK slice.
  def test_link_paths_and_ndebug_follow_the_configuration
    configs = build(resources: [], engine_mode: :prebuilt).targets.first.build_configurations
    assert_equal %w[Debug Release], configs.map(&:name).sort
    configs.each do |config|
      debug = config.name == 'Debug'
      { 'iphoneos' => 'ios-arm64', 'iphonesimulator' => 'ios-arm64-simulator' }.each do |sdk, slice|
        paths = setting_str(config, "LIBRARY_SEARCH_PATHS[sdk=#{sdk}*]")
        want = "prebuilt/#{slice}#{debug ? '-debug' : ''}\""
        assert_includes paths, want, "#{config.name} #{sdk}"
        refute_includes paths, "prebuilt/#{slice}-debug\"", "#{config.name} #{sdk} links the debug cook" unless debug
        assert_includes paths, "vendor/sdl3/lib/#{slice}\"", "#{config.name} #{sdk}"
      end
      defs = setting_str(config, 'GCC_PREPROCESSOR_DEFINITIONS')
      if debug
        refute_match(/\bNDEBUG\b/, defs)
      else
        assert_match(/\bNDEBUG=1\b/, defs)
      end
    end
  end

  # The cook phase run as Xcode runs it, against a fake ge root: which cook
  # each configuration asks for, the release-only refusal of the opt-out,
  # and the release check on every development marker.
  def run_cook_phase(configuration:, platform:, libge: '', skip: false)
    root = File.join(@tmp, 'fake-ge')
    FileUtils.mkdir_p(File.join(root, 'tools'))
    log = File.join(root, 'ensure.log')
    File.write(log, '')
    File.write(File.join(root, 'tools/verify-cook.py'), "import sys\nsys.exit(0)\n")
    %w[ensure-prebuilt.sh ensure-sdl.sh].each do |name|
      File.write(File.join(root, "tools/#{name}"), "#!/bin/bash\necho \"#{name} $*\" >> '#{log}'\n")
      File.chmod(0o755, File.join(root, "tools/#{name}"))
    end
    key = platform == 'iphoneos' ? 'ios-arm64' : 'ios-arm64-simulator'
    dir = File.join(root, 'prebuilt', configuration == 'Debug' ? "#{key}-debug" : key)
    FileUtils.mkdir_p(dir)
    File.binwrite(File.join(dir, 'libge.a'), "!<arch>\n#{libge}")
    script = build(resources: [], engine_mode: :prebuilt).targets.first.build_phases.first.shell_script
    script = script.sub(/^GE_ROOT=.*$/, "GE_ROOT='#{root}'")
    env = { 'CONFIGURATION' => configuration, 'PLATFORM_NAME' => platform,
            'GE_SKIP_ENSURE_PREBUILT' => skip ? '1' : nil }
    out, status = Open3.capture2e(env, '/bin/bash', '-c', script)
    [status.success?, File.read(log), out]
  end

  def test_cook_phase_asks_each_configuration_for_its_cook
    ok, log, out = run_cook_phase(configuration: 'Debug', platform: 'iphonesimulator')
    assert ok, out
    assert_includes log, 'ensure-prebuilt.sh --debug ios-arm64-simulator'
    ok, log, out = run_cook_phase(configuration: 'Release', platform: 'iphoneos')
    assert ok, out
    assert_includes log, "ensure-prebuilt.sh ios-arm64\n"
  end

  def test_cook_phase_refuses_the_opt_out_for_a_release
    ok, log, out = run_cook_phase(configuration: 'Release', platform: 'iphoneos', skip: true)
    refute ok, 'a Release build skipped its own cook'
    assert_match(/GE_SKIP_ENSURE_PREBUILT=1 is set for a Release build/, out)
    assert_empty log
    ok, log, out = run_cook_phase(configuration: 'Debug', platform: 'iphoneos', skip: true)
    assert ok, out
    assert_empty log
  end

  def test_cook_phase_fails_a_release_carrying_any_dev_marker
    ok, _log, out = run_cook_phase(configuration: 'Release', platform: 'iphoneos', libge: 'release only')
    assert ok, out
    ['SPYDER_APP_CHANNEL', 'SPYDER_DIAL', 'SPYDER_KEY', 'spyder app-channel peer', 'appchannel: dialing spyder', 'GE_IAP_MODE',
     'GE_BUNDLE_ID', 'build_chunk', 'review_step', 'AVSpeechSynthesizer',
     'commentary_heard', 'mic_speech', 'NOT HEARD: '].each do |marker|
      ok, _log, out = run_cook_phase(configuration: 'Release', platform: 'iphoneos', libge: "x #{marker} x")
      refute ok, "#{marker} passed the release check"
      assert_match(/carries development code/, out)
    end
    # The same markers are expected in a Debug cook.
    ok, _log, out = run_cook_phase(configuration: 'Debug', platform: 'iphoneos', libge: 'SPYDER_DIAL')
    assert ok, out
  end

  def test_source_engine_mode_compiles_ge_sources_and_drops_libge_link
    project = build(resources: [], engine_mode: :source)
    target = project.targets.first
    config = target.build_configurations.first

    refute_match(/\-lge\b/, setting_str(config, 'OTHER_LDFLAGS'))
    paths = source_phase_paths(project)
    assert_includes paths, '../ge/src/iap_apple.swift'
    assert_includes paths, '../ge/src/debug.cpp'
    assert_includes paths, '../ge/src/SessionHost.mm'
    assert_includes paths, '../ge/vendor/src/sqlpipe.cpp'
  end

  # 🎯T110: signing modes — ship (default) vs development device install.
  def test_preprocessor_definitions_inherit_and_mark_debug_only
    configs = build(resources: []).targets.first.build_configurations
    defs = configs.to_h { |c| [c.name, Array(c.build_settings['GCC_PREPROCESSOR_DEFINITIONS']).join(' ').split] }
    assert_includes defs.fetch('Debug'), '$(inherited)'
    assert_includes defs.fetch('Debug'), 'DEBUG=1'
    assert_includes defs.fetch('Debug'), 'GE_IOS'
    assert_includes defs.fetch('Release'), '$(inherited)'
    refute_includes defs.fetch('Release'), 'DEBUG=1'
  end

  def test_appstore_signing_is_the_default
    bs = app_build_settings(build(resources: []))
    assert_equal 'Manual', bs['CODE_SIGN_STYLE']
    assert_equal 'Apple Distribution', bs['CODE_SIGN_IDENTITY']
    assert_equal 'match AppStore com.example.testapp', bs['PROVISIONING_PROFILE_SPECIFIER']
  end

  def test_development_signing_mode
    bs = app_build_settings(build(resources: [], signing: :development, purpose: :dev))
    assert_equal 'Automatic', bs['CODE_SIGN_STYLE']
    assert_equal 'Apple Development', bs['CODE_SIGN_IDENTITY']
    assert_equal '', bs['PROVISIONING_PROFILE_SPECIFIER']
    # Simulator override is identical in both modes (sim never enforces signing).
    assert_equal '-', bs['CODE_SIGN_IDENTITY[sdk=iphonesimulator*]']
  end

  # 🎯T252: a development build is its own app beside the App Store one.
  def write_info_plist
    File.write(File.join(@ios_dir, 'Info.plist'), <<~PLIST)
      <?xml version="1.0" encoding="UTF-8"?>
      <!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
      <plist version="1.0"><dict>
        <key>CFBundleIdentifier</key><string>$(PRODUCT_BUNDLE_IDENTIFIER)</string>
        <key>CFBundleDisplayName</key><string>Test App</string>
        <key>CFBundleIconName</key><string>AppIcon</string>
      </dict></plist>
    PLIST
  end

  def test_development_signing_derives_the_dev_identity
    write_info_plist
    FileUtils.mkdir_p(File.join(@ios_dir, 'Assets.xcassets/AppIconDev.appiconset'))
    bs = app_build_settings(build(resources: [], signing: :development, purpose: :dev))
    assert_equal 'com.example.testapp.dev', bs['PRODUCT_BUNDLE_IDENTIFIER']
    assert_equal 'AppIconDev', bs['ASSETCATALOG_COMPILER_APPICON_NAME']
    assert_equal '.ge-dev/Info.plist', bs['INFOPLIST_FILE']
    plist = Xcodeproj::Plist.read_from_path(File.join(@ios_dir, '.ge-dev/Info.plist'))
    assert_equal 'TestApp Dev', plist['CFBundleDisplayName']
    # The literal icon name in the game's plist would hide the badged set.
    assert_equal 'AppIconDev', plist['CFBundleIconName']
    assert_equal '$(PRODUCT_BUNDLE_IDENTIFIER)', plist['CFBundleIdentifier']
    # Spoken commentary listens on the microphone in a dev build only.
    assert_match(/play-test notes/, plist['NSMicrophoneUsageDescription'])
    refute Xcodeproj::Plist.read_from_path(File.join(@ios_dir, 'Info.plist')).key?('NSMicrophoneUsageDescription')
    # The copy ignores itself so a game's git status stays clean.
    assert_equal "*\n", File.read(File.join(@ios_dir, '.ge-dev/.gitignore'))
    # The game's own plist keeps the store name.
    assert_equal 'Test App',
                 Xcodeproj::Plist.read_from_path(File.join(@ios_dir, 'Info.plist'))['CFBundleDisplayName']
  end

  def test_development_signing_keeps_the_store_icon_when_no_dev_icon_exists
    write_info_plist
    bs = app_build_settings(build(resources: [], signing: :development, purpose: :dev))
    plist = Xcodeproj::Plist.read_from_path(File.join(@ios_dir, '.ge-dev/Info.plist'))
    assert_equal 'AppIcon', plist['CFBundleIconName']
    assert_equal 'com.example.testapp.dev', bs['PRODUCT_BUNDLE_IDENTIFIER']
    assert_equal 'AppIcon', bs['ASSETCATALOG_COMPILER_APPICON_NAME']
  end

  def test_appstore_signing_keeps_the_store_identity
    write_info_plist
    FileUtils.mkdir_p(File.join(@ios_dir, 'Assets.xcassets/AppIconDev.appiconset'))
    bs = app_build_settings(build(resources: []))
    assert_equal 'com.example.testapp', bs['PRODUCT_BUNDLE_IDENTIFIER']
    refute bs['PRODUCT_BUNDLE_IDENTIFIER'].end_with?('.dev')
    assert_equal 'AppIcon', bs['ASSETCATALOG_COMPILER_APPICON_NAME']
    assert_equal 'Info.plist', bs['INFOPLIST_FILE']
    refute File.exist?(File.join(@ios_dir, '.ge-dev'))
  end

  # 🎯T252: the store app's identity-bound entitlements stay off a dev install.
  def write_entitlements(name, hash)
    path = File.join(@ios_dir, name)
    Xcodeproj::Plist.write_to_path(hash, path)
    path
  end

  STORE_ENTITLEMENTS = {
    'aps-environment' => 'production',
    'com.apple.developer.associated-domains' => ['applinks:game.example.com'],
    'com.apple.developer.game-center' => true,
  }.freeze

  def test_development_signing_drops_the_store_apps_identity_entitlements
    store = write_entitlements('Game.entitlements', STORE_ENTITLEMENTS)
    bs = app_build_settings(build(resources: [], signing: :development, purpose: :dev, entitlements: 'Game.entitlements'))
    assert_equal '.ge-dev/Game.entitlements', bs['CODE_SIGN_ENTITLEMENTS']
    derived = Xcodeproj::Plist.read_from_path(File.join(@ios_dir, '.ge-dev/Game.entitlements'))
    assert_equal({ 'com.apple.developer.game-center' => true }, derived)
    # The game's own file is not touched.
    assert_equal STORE_ENTITLEMENTS, Xcodeproj::Plist.read_from_path(store)
  end

  def test_app_store_signing_wires_the_entitlements_as_they_are
    write_entitlements('Game.entitlements', STORE_ENTITLEMENTS)
    bs = app_build_settings(build(resources: [], entitlements: 'Game.entitlements'))
    assert_equal 'Game.entitlements', bs['CODE_SIGN_ENTITLEMENTS']
    refute File.exist?(File.join(@ios_dir, '.ge-dev'))
  end

  def test_development_signing_uses_the_games_own_dev_entitlements_when_named
    write_entitlements('Game.entitlements', STORE_ENTITLEMENTS)
    write_entitlements('Game.dev.entitlements', { 'aps-environment' => 'development' })
    bs = app_build_settings(build(resources: [], signing: :development, purpose: :dev,
                                  entitlements: 'Game.entitlements', dev_entitlements: 'Game.dev.entitlements'))
    assert_equal 'Game.dev.entitlements', bs['CODE_SIGN_ENTITLEMENTS']
  end

  def test_no_entitlements_leaves_the_setting_unset
    bs = app_build_settings(build(resources: [], signing: :development, purpose: :dev))
    refute bs.key?('CODE_SIGN_ENTITLEMENTS')
  end

  def test_missing_entitlements_file_is_an_error_not_a_silent_skip
    assert_raises(ArgumentError) do
      build(resources: [], signing: :development, purpose: :dev, entitlements: 'Missing.entitlements')
    end
  end

  def test_signing_mode_resolves_from_env_when_not_passed
    ENV['GE_IOS_SIGNING'] = 'development'
    ENV['GE_IOS_PURPOSE'] = 'dev'
    bs = app_build_settings(build(resources: []))
    assert_equal 'Automatic', bs['CODE_SIGN_STYLE']
    assert_equal 'com.example.testapp.dev', bs['PRODUCT_BUNDLE_IDENTIFIER']
  ensure
    ENV.delete('GE_IOS_SIGNING')
    ENV.delete('GE_IOS_PURPOSE')
  end

  # 🎯T252: identity follows what the build is for, not how it is signed. A
  # store archive on a machine with no match profile is development-signed and
  # re-signed by the export; it must still be the store app.
  def test_development_signed_store_build_keeps_the_whole_store_identity
    write_info_plist
    FileUtils.mkdir_p(File.join(@ios_dir, 'Assets.xcassets/AppIconDev.appiconset'))
    write_entitlements('Game.entitlements', STORE_ENTITLEMENTS)
    bs = app_build_settings(build(resources: [], signing: :development, purpose: :store,
                                  entitlements: 'Game.entitlements'))
    assert_equal 'Automatic', bs['CODE_SIGN_STYLE']
    assert_equal 'Apple Development', bs['CODE_SIGN_IDENTITY']
    assert_equal 'com.example.testapp', bs['PRODUCT_BUNDLE_IDENTIFIER']
    assert_equal 'AppIcon', bs['ASSETCATALOG_COMPILER_APPICON_NAME']
    assert_equal 'Info.plist', bs['INFOPLIST_FILE']
    assert_equal 'Game.entitlements', bs['CODE_SIGN_ENTITLEMENTS']
    refute File.exist?(File.join(@ios_dir, '.ge-dev'))
  end

  def test_purpose_resolves_from_env_when_not_passed
    ENV['GE_IOS_SIGNING'] = 'development'
    ENV['GE_IOS_PURPOSE'] = 'store'
    bs = app_build_settings(build(resources: []))
    assert_equal 'com.example.testapp', bs['PRODUCT_BUNDLE_IDENTIFIER']
    assert_equal 'Automatic', bs['CODE_SIGN_STYLE']
  ensure
    ENV.delete('GE_IOS_SIGNING')
    ENV.delete('GE_IOS_PURPOSE')
  end

  # Development signing says nothing about purpose. Guessing store ships a
  # wrong-id app over the owner's; guessing dev ships a .dev id to the store.
  def test_development_signing_without_a_stated_purpose_is_an_error_naming_both_answers
    err = assert_raises(ArgumentError) { build(resources: [], signing: :development) }
    assert_match(/GE_IOS_PURPOSE=dev/, err.message)
    assert_match(/GE_IOS_PURPOSE=store/, err.message)
    assert_match(/com\.example\.testapp\.dev/, err.message)
  end

  def test_appstore_signing_defaults_to_the_store_purpose
    bs = app_build_settings(build(resources: []))
    assert_equal 'com.example.testapp', bs['PRODUCT_BUNDLE_IDENTIFIER']
  end

  def test_dev_purpose_needs_development_signing
    assert_raises(ArgumentError) { build(resources: [], signing: :appstore, purpose: :dev) }
  end

  def test_invalid_purpose_raises
    assert_raises(ArgumentError) { build(resources: [], signing: :development, purpose: :bogus) }
  end

  def test_xcodeproj_name_can_be_chosen_so_dev_and_store_projects_coexist
    ENV['GE_IOS_XCODEPROJ'] = 'TestApp-Store.xcodeproj'
    project = build(resources: [], signing: :development, purpose: :store)
    assert_equal 'com.example.testapp', app_build_settings(project)['PRODUCT_BUNDLE_IDENTIFIER']
    assert File.directory?(File.join(@ios_dir, 'TestApp-Store.xcodeproj'))
    refute File.directory?(File.join(@ios_dir, 'TestApp.xcodeproj'))
  ensure
    ENV.delete('GE_IOS_XCODEPROJ')
  end

  def test_xcodeproj_must_sit_in_the_ios_dir
    assert_raises(ArgumentError) { build(resources: [], xcodeproj: 'sub/TestApp.xcodeproj') }
  end

  def test_invalid_signing_mode_raises
    assert_raises(ArgumentError) { build(resources: [], signing: :bogus) }
  end
end
