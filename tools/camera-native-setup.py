#!/usr/bin/env python3
"""Phone-side setup for the native camera stack (mediaserverd / Camera.app). Run on the PC with the phone on SSH.

    python -I tools/camera-native-setup.py            # apply
    python -I tools/camera-native-setup.py --restore  # put the originals back

It only edits configuration files of the rootfs, keeping a .lavbak copy of each. See docs/CAMERA-NATIVE.md.
"""
import os
import plistlib
import subprocess
import sys

KEY = os.path.expanduser('~/.ssh/id_ed25519_lavender')
PHONE = 'root@192.168.7.2'
SETUP = '/System/Library/PrivateFrameworks/CMCapture.framework/D22/CameraSetup.plist'
SUBSERVERS = '/System/Library/Frameworks/MediaToolbox.framework/D22/SubServerConfiguration.plist'

# iPhone X hardware this phone does not have. With these present, mediaserverd prewarms the CoreImage portrait filter,
# CoreImage falls back to OpenGL ES (there is no Metal device in mediaserverd) and the process dies with pc = 0.
DROP = {'PortTypeFrontInfrared', 'PortTypeBackTelephoto', 'DepthProcessingParameters', 'SDOFRenderingParameters'}


def ssh(command, data=None):
    r = subprocess.run(['ssh', '-i', KEY, '-o', 'BatchMode=yes', PHONE, command], input=data, capture_output=True)
    if r.returncode != 0:
        sys.exit('ssh failed (%d): %s' % (r.returncode, r.stderr.decode(errors='replace')))
    return r.stdout


def original(path):
    """Contents of the untouched file, making the backup the first time."""
    return ssh('[ -e %s.lavbak ] || cp -p %s %s.lavbak; cat %s.lavbak' % (path, path, path, path))


def put(path, data):
    ssh('cat > %s.new && chmod 644 %s.new && mv %s.new %s' % (path, path, path, path), data)


def strip(node):
    if isinstance(node, dict):
        for k in list(node):
            if k in DROP:
                del node[k]
            else:
                strip(node[k])
    elif isinstance(node, list):
        for v in node:
            strip(v)


def main():
    if '--restore' in sys.argv:
        for path in (SETUP, SUBSERVERS):
            ssh('[ ! -e %s.lavbak ] || cp -p %s.lavbak %s' % (path, path, path))
        print('restored; restart mediaserverd or reboot')
        return

    setup = plistlib.loads(original(SETUP))
    strip(setup)
    put(SETUP, plistlib.dumps(setup, fmt=plistlib.FMT_BINARY))

    # start from the current file: it may already carry the key, set by hand before this script existed
    original(SUBSERVERS)
    sub = plistlib.loads(ssh('cat ' + SUBSERVERS))
    sub['StartRecorderServer'] = True
    put(SUBSERVERS, plistlib.dumps(sub, fmt=plistlib.FMT_BINARY))

    print('applied; restart mediaserverd (kill -9 its PID) or reboot')


if __name__ == '__main__':
    main()
