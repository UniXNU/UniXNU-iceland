# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Exercise the touch builder with synthetic inputs and a recording compiler."""
import os
import runpy
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch


build = runpy.run_path(str(Path(__file__).resolve().parents[1] / 'build_touch.py'))['build_touch_objects']
KERNEL = Path('System/Library/Frameworks/Kernel.framework/Versions/A/Headers')
HID = 'IOKit/hid/IOHIDDevice.h'
SYSTEM = 'IOKit/hidsystem/IOHIDDescriptorParser.h'
GRAPHICS = 'IOKit/graphics/IOGraphicsTypes.h'


def write(path, data=b''):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


class HidHeadersTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.pkg = self.root / 'checkouts/UniXNU-iceland/package'
        self.sdk = self.root / 'sdk'
        self.out = self.root / 'out'
        source = self.root / 'refer/IOHIDFamily'
        self.hid = source / 'IOHIDFamily/IOHIDDevice.h'
        self.system = source / 'IOHIDSystem' / SYSTEM
        self.graphics = self.sdk / KERNEL / GRAPHICS
        write(self.hid, b'A')
        write(self.system, b'system')
        write(self.graphics, b'graphics')
        write(self.root / 'checkouts/UniXNU-sheng/drivers/ShengHidInput/NativeHidInput.cpp')
        write(self.root / 'checkouts/UniXNU/drivers/QcomGeniSpi/GeniSpi.c')
        write(self.root / 'inputs/touch-fw/FW_NT36536_HUAXING.img', bytes(1024))
        write(self.pkg / 'hid-device-26C5035r.json', b'{"kernelcache_sha256":"test","slots":[],"bindings":{}}')

    def compile(self, out, fail=False):
        calls = {}

        def record(src, obj, flags):
            obj.touch()
            if '-DNATIVE_HID_SOURCE_API=1' not in flags:
                return
            i = flags.index('-DNATIVE_HID_SOURCE_API=1')
            inc = Path(flags[i + 2])
            self.assertEqual(flags[i + 1:i + 5], ('-I', str(inc), '-I', str(self.pkg / 'touch')))
            sdk = self.sdk if (self.sdk / KERNEL).is_dir() else self.root / '.cache/fakeroot'
            self.assertEqual(flags[i + 5:i + 7], ('-idirafter', str(sdk / KERNEL)))
            calls[src.name] = (inc, {str(p.relative_to(inc)): p.read_bytes() for p in inc.rglob('*.h')})
            self.last_include = inc
            if fail:
                raise RuntimeError('compiler failed')

        with patch.dict(os.environ, ICELAND_MACOS_SDK=str(self.sdk)), \
             patch.dict(build.__globals__, with_pogo_reports=lambda text, require: text, print=lambda *args: None):
            build(tree=self.root, pkg=self.pkg, out=out, slide=0, abi_sha='test', pure_target=0,
                  sdk='', triple='', objcopy='', compile_c=lambda *args: None, compile_cpp=record,
                  assemble=lambda *args: None, make_late=lambda *args: None, object_symbols=lambda raw: [],
                  object_vtable=None, discriminator=None, require=self.assertTrue, run=None)
        self.assertEqual(list(calls), ['NativeHidInput.cpp', 'IcelandMtpDevice.cpp', 'IcelandHidProbe.cpp'])
        self.assertEqual(calls['NativeHidInput.cpp'], calls['IcelandMtpDevice.cpp'])
        self.assertEqual(calls['NativeHidInput.cpp'], calls['IcelandHidProbe.cpp'])
        return calls['NativeHidInput.cpp'][1]

    def test_reused_output_matches_clean_after_update_and_removal(self):
        first = {HID: b'A', SYSTEM: b'system', GRAPHICS: b'graphics'}
        self.assertEqual(self.compile(self.out), first)
        self.assertEqual(self.compile(self.out), first)
        self.hid.write_bytes(b'B')
        self.system.unlink()
        self.graphics.unlink()
        clean = self.compile(self.root / 'clean')
        self.assertEqual(clean, {HID: b'B'})
        self.assertEqual(self.compile(self.out), clean)

    def test_sdk_switch_and_fallback(self):
        self.compile(self.out)
        self.sdk = self.root / 'other-sdk'
        write(self.sdk / KERNEL / GRAPHICS, b'new')
        self.assertEqual(self.compile(self.out)[GRAPHICS], b'new')
        self.sdk = self.root / 'missing-sdk'
        self.assertNotIn(GRAPHICS, self.compile(self.out))

    def test_failure_leaves_previous_output_alone(self):
        old = self.out / 'touch/include' / HID
        write(old, b'old')
        with self.assertRaisesRegex(RuntimeError, 'compiler failed'):
            self.compile(self.out, fail=True)
        self.assertFalse(self.last_include.exists())
        self.assertEqual(old.read_bytes(), b'old')
        self.assertEqual(self.compile(self.out)[HID], b'A')
        self.assertFalse(self.last_include.exists())
        self.assertEqual(old.read_bytes(), b'old')

    def test_missing_source_is_fatal_even_with_a_previous_copy(self):
        write(self.out / 'touch/include' / HID, b'old')
        self.hid.unlink()
        with self.assertRaisesRegex(AssertionError, 'Missing IOHIDFamily'):
            self.compile(self.out)
