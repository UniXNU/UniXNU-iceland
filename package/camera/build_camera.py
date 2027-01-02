# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build helper for OnePlus Pad 3 Pro (OPD2513) SM8850P Camera (SC820CS + CAMSS + Virtual UVC 1.1)."""
import json
from pathlib import Path
from build_uvc import emit_uvc_abi_header, verify_uvc_object


def build_camera_objects(
    *,
    tree: Path,
    pkg: Path,
    out: Path,
    slide: int,
    abi_sha: str,
    objcopy: str,
    compile_cpp,
    assemble,
    make_late,
    object_symbols,
    object_vtable,
    discriminator,
    require,
    run,
):
    cam_dir = pkg / 'camera'
    cam_out = out / 'camera'
    cam_out.mkdir(parents=True, exist_ok=True)
    require((cam_dir / 'IcelandCameraHw.c').is_file(), f'Missing {cam_dir / "IcelandCameraHw.c"}')
    require((cam_dir / 'IcelandCamera.cpp').is_file(), f'Missing {cam_dir / "IcelandCamera.cpp"}')
    require((cam_dir / 'IcelandCameraUvcBridge.cpp').is_file(), f'Missing {cam_dir / "IcelandCameraUvcBridge.cpp"}')

    # 1. Compile IcelandCameraHw.c with XNU's BSD C recipe
    hw_src = cam_dir / 'IcelandCameraHw.c'
    hw_o = cam_out / 'IcelandCameraHw.o'
    bsd_recipe = tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/bsd/DEVELOPMENT/kern_exec.o.json'
    bsd_rec = json.loads(bsd_recipe.read_text().strip().rstrip(','))
    cmd, argv, i = [], bsd_rec['arguments'], 0
    while i < len(argv):
        val = argv[i]
        if val == bsd_rec['file']:
            cmd.append(str(hw_src))
        elif val == '-o':
            cmd += ['-o', str(hw_o)]
            i += 1
        elif val in ('-MF', '-MT', '-MQ', '-MJ'):
            i += 1
        elif val in ('-MD', '-MMD', '-MP'):
            pass
        elif val == '-Xclang' and argv[i + 1].startswith('-W'):
            i += 1
        elif val in ('-O0', '-O1', '-O2', '-O3', '-Os'):
            cmd.append('-Oz')
        elif not val.startswith('-W'):
            cmd.append(val)
        i += 1
    cmd += [
        '-Oz', '-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-sign-compare',
        '-Wno-unused-function', '-Wno-unused-variable',
        '-I', str(cam_dir),
    ]
    run(cmd, cwd=bsd_rec['directory'])

    # 2. Compile IcelandCamera.cpp (IOService + IOUserClient)
    svc_o = cam_out / 'IcelandCamera.o'
    svc_late = cam_out / 'IcelandCamera.late.o'
    compile_cpp(cam_dir / 'IcelandCamera.cpp', svc_o, ('-I', str(cam_dir), '-DXNU_TARGET_OS_OSX=1'))
    make_late(objcopy, svc_o, svc_late, 'IcelandCamera.cpp')

    # 3. Compile IcelandCameraUvcBridge.cpp (RAW10 BGGR -> 1280x960 YUY2 adapter)
    bridge_o = cam_out / 'IcelandCameraUvcBridge.o'
    compile_cpp(cam_dir / 'IcelandCameraUvcBridge.cpp', bridge_o, ('-O2', '-I', str(cam_dir)))

    # 4. Compile & PAC-verify ShengVirtualUvc.cpp (pure-kernel USB 2.0 UVC 1.1 webcam)
    fixture = json.loads((cam_dir / 'usb-uvc-26C5035r.json').read_text())
    require(fixture['kernelcache_sha256'] == abi_sha, 'Virtual UVC fixture kernelcache SHA-256 mismatch')
    emit_uvc_abi_header(fixture, cam_out / 'OriginalUsbUvcABI.h')

    uvc_o = cam_out / 'ShengVirtualUvc.o'
    uvc_late = cam_out / 'ShengVirtualUvc.late.o'
    compile_cpp(cam_dir / 'ShengVirtualUvc.cpp', uvc_o, ('-Oz', '-I', str(cam_out), '-I', str(cam_dir)))
    bindings, data_syms = verify_uvc_object(
        fixture, uvc_o, slide, object_symbols, object_vtable, discriminator, require
    )
    asm_text = '.text\n.p2align 2\n'
    asm_addr = ''
    for name, va in sorted(bindings.items()):
        if name in data_syms:
            asm_addr += f'.globl {name}\n.set {name}, {va:#x}\n'
        else:
            asm_addr += f'.globl {name}.original\n.set {name}.original, {va:#x}\n'
            asm_text += f'.globl {name}\n{name}:\n bti c\n b {name}.original\n'
    (cam_out / 'uvc-bindings.S').write_text(asm_text)
    (cam_out / 'uvc-addresses.S').write_text(asm_addr)
    assemble(cam_out / 'uvc-bindings.S', cam_out / 'uvc-bindings.o')
    assemble(cam_out / 'uvc-addresses.S', cam_out / 'uvc-addresses.o')
    make_late(objcopy, uvc_o, uvc_late, 'ShengVirtualUvc.cpp')

    print(f'SUCCESS IcelandCamera + Virtual UVC 1.1 ({len(fixture["controller"]["slots"])} HC + {len(fixture["port"]["slots"])} Port PAC slots)')
    return [hw_o, svc_late, bridge_o, uvc_late, cam_out / 'uvc-bindings.o', cam_out / 'uvc-addresses.o']
