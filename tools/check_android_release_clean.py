#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Fail a release APK or AAB that carries ge's development-only machinery.

It reads the bytes that ship, not the build scripts that should have left
things out. A release or Play build must not:

  - be debuggable (android:debuggable in the manifest);
  - hold INTERNET unless the game's own manifest declares it
    (--source-manifest; ge adds INTERNET to debug builds only);
  - hold REQUEST_INSTALL_PACKAGES, which the dev self-updater needs and
    Play policy rejects;
  - hold POST_NOTIFICATIONS unless the game's own manifest declares it
    (--source-manifest; the dev self-updater's "Updated — tap to reopen"
    notice is the only reason ge adds it, to debug builds only);
  - hold RECORD_AUDIO unless the game's own manifest declares it
    (--source-manifest; spoken play-test commentary is the only reason ge
    adds it, to debug builds only);
  - carry the baked spyder dial-in address or its spyder's key (resources
    ge_spyder_dial, ge_spyder_key);
  - carry ge's dev bridge or self-updater in dex: the class names and the
    string constants they use (R8 renames classes, never these strings);
  - carry native code compiled without NDEBUG: the app channel, its
    environment switches and the store test switch, found by several
    independent strings so one renamed log line cannot blind the check.

Every section the check reads must be present (manifest, dex, resource
table, arm64 native libraries); an artifact missing one fails rather than
passing unread. Every manifest is decoded (binary XML in an APK, protobuf
XML in each module of an AAB), not searched as bytes, and native markers are
searched in every ABI.
"""

import argparse
import os
import struct
import sys
import zipfile
import xml.etree.ElementTree as ET

ATTR_DEBUGGABLE = 0x0101000F
ATTR_NAME = 0x01010003
INTERNET = 'android.permission.INTERNET'
INSTALL_PACKAGES = 'android.permission.REQUEST_INSTALL_PACKAGES'
SILENT_UPDATES = 'android.permission.UPDATE_PACKAGES_WITHOUT_USER_ACTION'
POST_NOTIFICATIONS = 'android.permission.POST_NOTIFICATIONS'
RECORD_AUDIO = 'android.permission.RECORD_AUDIO'

# (what, marker) per file class. Markers are searched as UTF-8 and UTF-16LE.
RESOURCE_MARKERS = [
    ('spyder dial-in address resource', 'ge_spyder_dial'),
    ('spyder key resource', 'ge_spyder_key'),
]
DEX_MARKERS = [
    ('dev bridge class ge.GeDevBridge', 'Lge/GeDevBridge;'),
    ('self-updater class ge.GeDevUpdate', 'Lge/GeDevUpdate;'),
    ('launch-extra gate ge.GeLaunchEnv', 'Lge/GeLaunchEnv;'),
    ('dial-in resource lookup', 'ge_spyder_dial'),
    ('spyder key resource lookup', 'ge_spyder_key'),
    ('app channel launch extra', 'SPYDER_APP_CHANNEL'),
    ('dial-in environment', 'SPYDER_DIAL'),
    ('spyder key environment', 'SPYDER_KEY'),
    # GeDevUpdate's own strings: R8 renames the class, never these.
    ('self-updater log tag', 'ge.devupdate'),
    ('self-updater staging directory', 'ge-update-stage'),
    ('self-updater environment', 'GE_UPDATE_DIR'),
    ('reopen notification channel', 'ge_dev_update'),
    ('reopen token', 'ge-update-reopen'),
    ('spoken command class ge.GeCommandEars', 'Lge/GeCommandEars;'),
    ('spoken command log tag', 'ge.commands'),
    # Review mode's speech (ge.GeTts): the class, and its log tag.
    ('review speech class ge.GeTts', 'Lge/GeTts;'),
    ('review speech log tag', 'ge.review.tts'),
    # Spoken video (ge.GeClipRecorder): the class, and its log tag.
    ('spoken video class ge.GeClipRecorder', 'Lge/GeClipRecorder;'),
    ('spoken video log tag', 'ge.commentary.clip'),
]
NATIVE_MARKERS = [
    ('app channel dial log', 'appchannel: dialing spyder'),
    ('app channel environment switch', 'SPYDER_APP_CHANNEL'),
    ('dial-in environment switch', 'SPYDER_DIAL'),
    ('spyder key environment switch', 'SPYDER_KEY'),
    ('app channel peer proof', 'spyder app-channel peer'),
    ('dial-in identity environment', 'GE_BUNDLE_ID'),
    ('store test switch', 'GE_IAP_MODE'),
    ('self-updater environment', 'GE_UPDATE_DIR'),
    ('self-updater fetch', 'build_chunk'),
    ('self-updater native entry', 'Java_ge_GeDevUpdate'),
    # Spoken commentary (src/commentary.cpp): the microphone and the voice
    # detector are debug only.
    ('commentary lease method', 'commentary_heard'),
    ('commentary speech push', 'mic_speech'),
    # The microphone's dot (src/commentary_mark.cpp).
    ('microphone dot', 'NOT HEARD: '),
    ('spoken command native entry', 'Java_ge_GeCommandEars'),
    # Review mode (src/review.cpp) and its speech (src/tts*.cpp).
    ('review mode method', 'review_step'),
    ('review speech class', 'ge.GeTts'),
    # Spoken video (src/commentary_clip*.cpp).
    ('spoken video class', 'ge.GeClipRecorder'),
    ('spoken video note', 'Video clip'),
]


class Malformed(Exception):
    pass


# ── APK binary XML (AXML) ─────────────────────────────────────────────

def _axml_strings(data, off):
    _, hsize, _size, count, _styles, flags, str_start, _style_start = struct.unpack_from('<HHIIIIII', data, off)
    utf8 = bool(flags & 0x100)
    offsets = struct.unpack_from(f'<{count}I', data, off + hsize)
    base = off + str_start
    out = []
    for o in offsets:
        p = base + o
        if utf8:
            n = data[p]
            p += 2 if n & 0x80 else 1
            n = data[p]
            if n & 0x80:
                n = ((n & 0x7F) << 8) | data[p + 1]
                p += 2
            else:
                p += 1
            out.append(data[p:p + n].decode('utf-8', 'replace'))
        else:
            n = struct.unpack_from('<H', data, p)[0]
            p += 2
            if n & 0x8000:
                n = ((n & 0x7FFF) << 16) | struct.unpack_from('<H', data, p)[0]
                p += 2
            out.append(data[p:p + 2 * n].decode('utf-16-le', 'replace'))
    return out


def axml_elements(data):
    """Yield (element name, [(attr name, res id, string value, typed data, typed type)])."""
    if len(data) < 8 or struct.unpack_from('<H', data, 0)[0] != 0x0003:
        raise Malformed('not binary XML')
    strings, resmap = [], []
    off = struct.unpack_from('<H', data, 2)[0]
    while off + 8 <= len(data):
        ctype, hsize, size = struct.unpack_from('<HHI', data, off)
        if size < 8:
            raise Malformed('bad chunk size')
        if ctype == 0x0001:
            strings = _axml_strings(data, off)
        elif ctype == 0x0180:
            resmap = list(struct.unpack_from(f'<{(size - hsize) // 4}I', data, off + hsize))
        elif ctype == 0x0102:
            _ns, name, astart, asize, acount = struct.unpack_from('<IIHHH', data, off + hsize)
            attrs = []
            for i in range(acount):
                a = off + hsize + astart + i * asize
                _ans, aname, raw, _vsize, _res0, vtype, vdata = struct.unpack_from('<IIIHBBI', data, a)
                rid = resmap[aname] if aname < len(resmap) else 0
                sval = strings[raw] if raw != 0xFFFFFFFF and raw < len(strings) else None
                if sval is None and vtype == 0x03 and vdata < len(strings):
                    sval = strings[vdata]
                attrs.append((strings[aname] if aname < len(strings) else '', rid, sval, vdata, vtype))
            yield (strings[name] if name < len(strings) else ''), attrs
        off += size


TYPE_REFERENCE = 0x01
TYPE_ATTRIBUTE = 0x02


def axml_facts(data):
    """(debuggable, permissions, unresolved): unresolved lists attributes whose
    value is a resource reference this check cannot read, so cannot clear."""
    debuggable, perms, unresolved = False, set(), []
    for name, attrs in axml_elements(data):
        for aname, rid, sval, vdata, vtype in attrs:
            if name == 'application' and (rid == ATTR_DEBUGGABLE or aname == 'debuggable'):
                if (vtype == 0x12 and vdata != 0) or (sval or '').lower() == 'true':
                    debuggable = True
                elif vtype in (TYPE_REFERENCE, TYPE_ATTRIBUTE):
                    unresolved.append('android:debuggable is a resource reference')
            if name.startswith('uses-permission') and (rid == ATTR_NAME or aname == 'name') and sval:
                perms.add(sval)
    return debuggable, perms, unresolved


# ── AAB protobuf XML (aapt2 Resources.proto XmlNode) ─────────────────

def _varint(b, i):
    shift = val = 0
    while True:
        if i >= len(b):
            raise Malformed('truncated varint')
        c = b[i]
        i += 1
        val |= (c & 0x7F) << shift
        if not c & 0x80:
            return val, i
        shift += 7


def pb_fields(b):
    """Yield (field number, wire type, value) for one protobuf message."""
    i = 0
    while i < len(b):
        key, i = _varint(b, i)
        f, wt = key >> 3, key & 7
        if wt == 0:
            v, i = _varint(b, i)
        elif wt == 2:
            n, i = _varint(b, i)
            v = b[i:i + n]
            if len(v) != n:
                raise Malformed('truncated field')
            i += n
        elif wt == 1:
            v = b[i:i + 8]
            i += 8
        elif wt == 5:
            v = b[i:i + 4]
            i += 4
        else:
            raise Malformed(f'wire type {wt}')
        yield f, wt, v


def pb_elements(node):
    """Walk XmlNode → yield (element name, [(attr name, res id, value, bool or None, is reference)])."""
    for f, _wt, v in pb_fields(node):
        if f != 1:  # XmlNode.element
            continue
        name, attrs, children = '', [], []
        for ef, _ewt, ev in pb_fields(v):
            if ef == 3:
                name = ev.decode('utf-8', 'replace')
            elif ef == 4:
                aname, rid, val, boolean, ref = '', 0, None, None, False
                for af, _awt, av in pb_fields(ev):
                    if af == 2:
                        aname = av.decode('utf-8', 'replace')
                    elif af == 3:
                        val = av.decode('utf-8', 'replace')
                    elif af == 5:
                        rid = av
                    elif af == 6:  # compiled_item: Item
                        for itf, _itwt, itv in pb_fields(av):
                            if itf == 1:  # Reference: a value this check cannot resolve
                                ref = True
                            elif itf == 7:  # Primitive
                                for pf, _pwt, pv in pb_fields(itv):
                                    if pf == 8:
                                        boolean = bool(pv)
                            elif itf in (2, 3):  # String / RawString {value=1}
                                for sf, _swt, sv in pb_fields(itv):
                                    if sf == 1:
                                        val = sv.decode('utf-8', 'replace')
                attrs.append((aname, rid, val, boolean, ref))
            elif ef == 5:
                children.append(ev)
        yield name, attrs
        for c in children:
            yield from pb_elements(c)


def pb_facts(data):
    debuggable, perms, unresolved = False, set(), []
    for name, attrs in pb_elements(data):
        for aname, rid, val, boolean, ref in attrs:
            if name == 'application' and (rid == ATTR_DEBUGGABLE or aname == 'debuggable'):
                if boolean or (val or '').lower() == 'true':
                    debuggable = True
                elif ref:
                    unresolved.append('android:debuggable is a resource reference')
            if name.startswith('uses-permission') and (rid == ATTR_NAME or aname == 'name') and val:
                perms.add(val)
    return debuggable, perms, unresolved


# ── source manifests (text XML) ──────────────────────────────────────

ANDROID_NS = '{http://schemas.android.com/apk/res/android}'
TOOLS_NS = '{http://schemas.android.com/tools}'


def declares(manifest_path, perm):
    """Whether a source manifest asks for perm: a uses-permission (any
    variant) naming it that the manifest merger keeps. An element marked
    tools:node="remove" (or removeAll) takes the permission away. Raises
    Malformed when the file cannot be read as XML."""
    try:
        root = ET.parse(manifest_path).getroot()
    except (ET.ParseError, OSError) as e:
        raise Malformed(f'{manifest_path}: cannot read the source manifest ({e})')
    for el in root.iter():
        if not isinstance(el.tag, str) or not el.tag.startswith('uses-permission'):
            continue
        if el.get(ANDROID_NS + 'name') != perm:
            continue
        if el.get(TOOLS_NS + 'node', '') in ('remove', 'removeAll'):
            continue
        return True
    return False


# ── the check ─────────────────────────────────────────────────────────

def _has(data, marker):
    return marker.encode('utf-8') in data or marker.encode('utf-16-le') in data


def findings(path, source_manifests=()):
    out = []
    with zipfile.ZipFile(path) as z:
        names = [n for n in z.namelist() if not n.startswith('BUNDLE-METADATA/')]
        if 'base/manifest/AndroidManifest.xml' in names:
            # Every module ships: feature and asset modules have manifests too.
            kind = 'aab'
            manifests = sorted(n for n in names if n.endswith('/manifest/AndroidManifest.xml'))
            resources = [n for n in names if n.endswith('/resources.pb')]
        elif 'AndroidManifest.xml' in names:
            kind, manifests = 'apk', ['AndroidManifest.xml']
            resources = [n for n in names if n == 'resources.arsc']
        else:
            return ['no AndroidManifest.xml; not an APK or AAB']
        dex = [n for n in names if n.endswith('.dex')]
        # Markers are searched in every ABI; arm64 is the one that must exist.
        native = [n for n in names if n.endswith('.so')]
        arm64 = [n for n in native if '/arm64-v8a/' in '/' + n]
        for what, found in (('resource table', resources), ('dex', dex), ('arm64 native libraries', arm64)):
            if not found:
                out.append(f'missing section: {what} (cannot check what is not there)')

        debuggable, perms = False, set()
        for manifest in manifests:
            try:
                d, p, unresolved = (pb_facts if kind == 'aab' else axml_facts)(z.read(manifest))
            except (Malformed, struct.error, IndexError, UnicodeError) as e:
                return out + [f'{manifest}: cannot decode manifest ({e})']
            debuggable, perms = debuggable or d, perms | p
            out += [f'{manifest}: {u}; the check cannot tell whether the build is debuggable' for u in unresolved]
        if debuggable:
            out.append('manifest: android:debuggable="true"')
        for perm in (INSTALL_PACKAGES, SILENT_UPDATES):
            if perm in perms:
                out.append(f'manifest: {perm}')
        # Permissions ge adds to debug builds that the game may also need for
        # itself: fine when the game's own manifest declares them.
        for perm in (INTERNET, POST_NOTIFICATIONS, RECORD_AUDIO):
            if perm not in perms:
                continue
            try:
                own = any(declares(m, perm) for m in source_manifests)
            except Malformed as e:
                out.append(f'manifest: {perm}, and {e}')
                continue
            if not own:
                out.append(f'manifest: {perm}, which the game\'s own manifest does not declare'
                           + ('' if source_manifests else ' (no --source-manifest given)'))

        for group, markers in ((resources, RESOURCE_MARKERS), (dex, DEX_MARKERS), (native, NATIVE_MARKERS)):
            for name in group:
                data = z.read(name)
                for what, marker in markers:
                    if _has(data, marker):
                        out.append(f'{what} ({marker!r}) in {name}')
    return out


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('artifact', nargs='*', help='release .apk or .aab')
    parser.add_argument('--bundle-dir', action='append', default=[],
                        help='check every .aab in this directory; fails when it has none (repeatable)')
    parser.add_argument('--fail', action='append', default=[], metavar='REASON',
                        help='fail with this reason (the build found a release-unsafe setting)')
    parser.add_argument('--source-manifest', action='append', default=[],
                        help="the game's own AndroidManifest.xml (repeatable); INTERNET passes only if one declares it")
    args = parser.parse_args(argv)
    bad = False
    for reason in args.fail:
        print(f'android-release-clean: {reason}', file=sys.stderr)
        bad = True
    artifacts = list(args.artifact)
    for d in args.bundle_dir:
        aabs = sorted(os.path.join(d, n) for n in os.listdir(d) if n.endswith('.aab')) if os.path.isdir(d) else []
        if not aabs:
            print(f'android-release-clean: {d}: no .aab produced', file=sys.stderr)
            bad = True
        artifacts += aabs
    if not artifacts and not bad:
        parser.error('nothing to check: give an artifact or --bundle-dir')
    for path in artifacts:
        try:
            found = findings(path, args.source_manifest)
        except (OSError, zipfile.BadZipFile) as e:
            found = [f'cannot read: {e}']
        if found:
            bad = True
            for f in found:
                print(f'android-release-clean: {path}: {f}', file=sys.stderr)
        else:
            print(f'android-release-clean: {path}: no development machinery')
    if bad:
        print('android-release-clean: a release build must not contain ge development '
              'machinery (see tools/check_android_release_clean.py)', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
