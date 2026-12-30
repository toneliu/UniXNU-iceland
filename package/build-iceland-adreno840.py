#!/usr/bin/env python3
"""Build pure UniXNU Adreno 840 (SM8850P) kernel GPU driver archive for OPD2513 macOS 27.3 (26C5035r, arm64e).

Produces build/adreno740/libAdreno740.a consumed by build-xnu-4k-baseline.sh when CONFIG_XNU_NATIVE_ADRENO=y.
Uses ONLY clean upstream UniXNU kits (ArmSmmu4K, AdrenoFirmware, AdrenoPM4), drivers/Adreno740 core,
staged AGXAccelerator bound against IOGraphicsFamily IOAccelerator (26C5035r), A8XX register overrides,
and verified OPD2513 gen80200 firmware blobs.
"""
import argparse
import hashlib
import json
import os
import shutil
import struct
import subprocess
from pathlib import Path

DEVICE_DEFAULT = Path(__file__).resolve().parents[1]

EXPECTED_FIRMWARE = {
    'iceland_gmu_firmware': ('gen80200_gmu.bin', '7e2f9381dbae6ba3eda632e51e07377a90a9549e2e164a033255ab4ecd431ba8'),
    'iceland_sqe_firmware': ('gen80200_sqe.fw', '1f1c7bae8050a9910902ec42b3d741ff3a68bc21114dea966a502ade2a9b606d'),
    'iceland_aqe_firmware': ('gen80200_aqe.fw', 'ed7916ca84e663d63fa94b0d40cc8c222e362e6cff860c539a8cca30d3721b68'),
    'iceland_zap_firmware': ('gen80200_zap.mbn', '36ed0f27e04909bc961286041ae918fbf9f81e7d88381b6b87a1a3ccf12cb862'),
}


def require(cond, msg):
    if not cond:
        raise SystemExit(f'FATAL: {msg}')


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(cmd, **kw):
    res = subprocess.run([str(x) for x in cmd], text=True,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **kw)
    if res.returncode != 0:
        raise SystemExit(f'Command failed ({res.returncode}): {cmd}\n{res.stdout[-5000:]}')
    return res.stdout


def globalize_macho_symbol(obj_path: Path, sym_name: str):
    data = bytearray(obj_path.read_bytes())
    magic, _, _, _, ncmds, _, _, _ = struct.unpack_from('<8I', data, 0)
    require(magic == 0xfeedfacf, f'Not 64-bit Mach-O: {obj_path}')
    off = 32
    symtab_off = dysymtab_off = None
    sections = []
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from('<II', data, off)
        if cmd == 0x19:
            nsects = struct.unpack_from('<I', data, off + 64)[0]
            sect_off = off + 72
            for _ in range(nsects):
                reloff, nreloc = struct.unpack_from('<II', data, sect_off + 56)
                sections.append((reloff, nreloc))
                sect_off += 80
        elif cmd == 0x02:
            symtab_off = off
        elif cmd == 0x0b:
            dysymtab_off = off
        off += cmdsize
    require(symtab_off is not None, f'No LC_SYMTAB in {obj_path}')
    symoff, nsyms, stroff, strsize = struct.unpack_from('<4I', data, symtab_off + 8)
    target_idx = None
    for i in range(nsyms):
        n_strx, n_type, _, _, _ = struct.unpack_from('<IBBHQ', data, symoff + i * 16)
        end = data.find(b'\0', stroff + n_strx, stroff + strsize)
        name = data[stroff + n_strx:end].decode('ascii', 'replace')
        if name == sym_name:
            target_idx = i
            data[symoff + i * 16 + 4] = n_type | 0x01
            break
    require(target_idx is not None, f'Symbol {sym_name} not found in {obj_path}')
    if dysymtab_off is not None:
        ilocalsym, nlocalsym, iextdefsym, nextdefsym = struct.unpack_from('<4I', data, dysymtab_off + 8)
        if ilocalsym <= target_idx < ilocalsym + nlocalsym and iextdefsym == ilocalsym + nlocalsym:
            swap_idx = ilocalsym + nlocalsym - 1
            if target_idx != swap_idx:
                a_off = symoff + target_idx * 16
                b_off = symoff + swap_idx * 16
                tmp = bytes(data[a_off:a_off + 16])
                data[a_off:a_off + 16] = data[b_off:b_off + 16]
                data[b_off:b_off + 16] = tmp
                for reloff, nreloc in sections:
                    for r in range(nreloc):
                        ro = reloff + r * 8
                        _, info = struct.unpack_from('<II', data, ro)
                        if (info >> 27) & 1:
                            snum = info & 0xffffff
                            if snum == target_idx:
                                struct.pack_into('<I', data, ro + 4, (info & ~0xffffff) | swap_idx)
                            elif snum == swap_idx:
                                struct.pack_into('<I', data, ro + 4, (info & ~0xffffff) | target_idx)
            struct.pack_into('<4I', data, dysymtab_off + 8, ilocalsym, nlocalsym - 1, iextdefsym - 1, nextdefsym + 1)
    obj_path.write_bytes(data)


def make_late(objcopy: str, src_o: Path, late_o: Path, src_filename: str):
    run([objcopy, '--remove-section=__DATA,__mod_init_func', str(src_o), str(late_o)])
    globalize_macho_symbol(late_o, f'__GLOBAL__sub_I_{src_filename}')


def macho(data: bytes):
    magic, cpu, _, _, count = struct.unpack_from('<5I', data)
    require(magic == 0xfeedfacf and cpu == 0x100000c, 'arm64 Mach-O object expected')
    commands, segments, offset = [], [], 32
    for _ in range(count):
        command, size = struct.unpack_from('<2I', data, offset)
        commands.append((command, offset, size))
        if command == 0x19:
            nsects = struct.unpack_from('<I', data, offset + 64)[0]
            sections = []
            for i in range(nsects):
                at = offset + 72 + 80 * i
                va, length, fileoff = struct.unpack_from('<QQI', data, at + 32)
                sections.append({'name': data[at:at + 16].rstrip(b'\0').decode(),
                                 'va': va, 'size': length, 'fileoff': fileoff, 'command_offset': at})
            segments.append({'sections': sections})
        offset += size
    return {'commands': commands, 'segments': segments}


def object_symbols(data: bytes):
    st = next(p for c, p, _ in macho(data)['commands'] if c == 2)
    sy, count, strings, _ = struct.unpack_from('<4I', data, st + 8)
    found = []
    for i in range(count):
        ix, kind, _, _, va = struct.unpack_from('<IBBHQ', data, sy + i * 16)
        found.append((data[strings + ix:data.index(b'\0', strings + ix)].decode(), va, kind))
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tree', type=Path, default=Path.cwd())
    parser.add_argument('--device', type=Path, default=Path(os.environ.get('UNIXNU_DEVICE', str(DEVICE_DEFAULT))))
    args = parser.parse_args()

    tree = args.tree.resolve()
    device = args.device.resolve()
    unixnu = (device.parent / 'UniXNU').resolve()
    a840_dir = device / 'package/adreno840'

    def locate(rel: str) -> Path:
        p = tree / rel
        return p if p.exists() else (unixnu / rel)

    adreno_dir = locate('drivers/Adreno740')
    metal_dir = locate('drivers/AdrenoMetal')
    smmu_dir = locate('kits/ArmSmmu4K')
    fw_kit_dir = locate('kits/AdrenoFirmware')
    pm4_dir = locate('kits/AdrenoPM4')
    default_fw_dir = device.parents[1] / 'inputs/gpu-fw'
    fw_dir = Path(os.environ.get('ICELAND_GPU_FW_DIR', str(default_fw_dir)))

    out = tree / 'build/adreno740'
    objs_dir = out / 'objs'
    objs_dir.mkdir(parents=True, exist_ok=True)

    objcopy = shutil.which('llvm-objcopy') or '/opt/unixnu-linux/llvm/bin/llvm-objcopy'
    recipe_path = tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT/IOPlatformExpert.cpo.json'
    rec = json.loads(recipe_path.read_text().strip().rstrip(','))

    clang_bin = rec['arguments'][0]
    asm_base = [clang_bin]
    for idx, tok in enumerate(rec['arguments']):
        if tok in ('-target', '-isysroot', '-arch') and idx + 1 < len(rec['arguments']):
            asm_base += [tok, rec['arguments'][idx + 1]]
        elif tok.startswith('--target='):
            asm_base.append(tok)

    common_includes = (
        '-I', str(a840_dir),
        '-I', str(adreno_dir),
        '-I', str(smmu_dir),
        '-I', str(fw_kit_dir),
        '-I', str(pm4_dir),
        '-I', str(metal_dir),
        '-I', str(tree / '.cache/xnu-work/osfmk'),
    )

    def compile_cpp(src: Path, dst: Path, extra=()):
        cmd, argv, i = [], rec['arguments'], 0
        while i < len(argv):
            val = argv[i]
            if val == rec['file']:
                cmd.append(str(src))
            elif val == '-o':
                cmd += ['-o', str(dst)]
                i += 1
            elif val in ('-MF', '-MT', '-MQ', '-MJ'):
                i += 1
            elif val in ('-MD', '-MMD', '-MP'):
                pass
            elif val == '-Xclang' and argv[i + 1].startswith('-W'):
                i += 1
            elif not val.startswith('-W'):
                cmd.append(val)
            i += 1
        cmd += ['-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-Wno-unnecessary-virtual-specifier',
                '-Wno-c99-designator', '-Wno-reorder-init-list', '-Wno-deprecated-enum-enum-conversion',
                '-Wno-missing-designated-field-initializers', '-Wno-unused-but-set-global', '-Wno-overloaded-virtual',
                *common_includes, *extra]
        run(cmd, cwd=rec['directory'])

    def compile_c(src: Path, dst: Path, extra=()):
        cmd, argv, i = [], rec['arguments'], 0
        while i < len(argv):
            val = argv[i]
            if val == rec['file']:
                cmd += ['-x', 'c', str(src)]
            elif val == '-o':
                cmd += ['-o', str(dst)]
                i += 1
            elif val in ('-MF', '-MT', '-MQ', '-MJ', '-x'):
                i += 1
            elif val == '-mllvm' and i + 1 < len(argv) and 'global-dtor' in argv[i + 1]:
                i += 1
            elif val in ('-xc++', '--driver-mode=g++', '-MD', '-MMD', '-MP', '-fno-rtti', '-fno-exceptions',
                         '-fapple-kext', '-fno-use-cxa-atexit', '-mkernel', '-fsized-deallocation',
                         '-fc++-static-destructors=none') or val.startswith('-std=') or val.startswith('-stdlib='):
                pass
            elif val == '-Xclang' and (argv[i + 1].startswith('-W') or 'c++' in argv[i + 1]):
                i += 1
            elif not val.startswith('-W'):
                cmd.append(val)
            i += 1
        cmd += ['-std=gnu11', '-ffreestanding', '-fno-builtin', '-Wall', '-Wextra', '-Werror',
                '-Wno-unused-parameter', '-Wno-unused-command-line-argument', *common_includes, *extra]
        run(cmd, cwd=rec['directory'])

    def assemble(src_s: Path, dst_o: Path):
        run([*asm_base, '-c', str(src_s), '-o', str(dst_o)])

    objects = []

    # 1. Embed verified OPD2513 gen80200 GPU firmware blobs
    fw_asm = ['\t.section __DATA,__const\n']
    for sym, (fname, expected_sha) in EXPECTED_FIRMWARE.items():
        fpath = fw_dir / fname
        require(fpath.is_file(), f'Missing GPU firmware: {fpath}')
        actual = sha(fpath)
        require(actual == expected_sha, f'SHA-256 mismatch for {fname}: got {actual}, want {expected_sha}')
        size = fpath.stat().st_size
        fw_asm.append(
            f'\t.p2align 4\n'
            f'\t.globl _{sym}\n'
            f'_{sym}:\n'
            f'\t.incbin "{fpath}"\n'
            f'\t.p2align 3\n'
            f'\t.globl _{sym}_size\n'
            f'_{sym}_size:\n'
            f'\t.quad {size}\n'
        )
    fw_s = objs_dir / 'iceland_gpu_firmware.S'
    fw_o = objs_dir / 'iceland_gpu_firmware.o'
    fw_s.write_text(''.join(fw_asm))
    assemble(fw_s, fw_o)
    objects.append(fw_o)

    # 2. Compile upstream UniXNU C kits (ArmSmmu4K, AdrenoFirmware, AdrenoPM4)
    c_sources = [
        smmu_dir / 'ArmSmmu4K.c',
        smmu_dir / 'ArmSmmu4KAudit.c',
        smmu_dir / 'ArmSmmu4KContext.c',
        smmu_dir / 'ArmSmmu4KLive.c',
        smmu_dir / 'ArmSmmu4KMmio.c',
        smmu_dir / 'ArmSmmu4KProgram.c',
        smmu_dir / 'ArmSmmu4KStreams.c',
        smmu_dir / 'ArmSmmu4KTableMemory.c',
        fw_kit_dir / 'AdrenoFirmware.c',
        fw_kit_dir / 'AdrenoHfi.c',
        pm4_dir / 'AdrenoPM4.c',
        a840_dir / 'IcelandCmdDb.c',
        a840_dir / 'IcelandGmu.c',
        a840_dir / 'IcelandHfi.c',
    ]
    for src in c_sources:
        dst = objs_dir / (src.stem + '.o')
        compile_c(src, dst)
        objects.append(dst)

    # 3. Compile upstream UniXNU Adreno740 runtime + A8XX overrides + IcelandGpuPower
    cpp_sources = [
        adreno_dir / 'NativeAdrenoCpu.cpp',
        adreno_dir / 'NativeAdrenoGmuContext.cpp',
        adreno_dir / 'NativeAdrenoGmuMemory.cpp',
        adreno_dir / 'NativeAdrenoMemory.cpp',
        adreno_dir / 'NativeAdrenoPool.cpp',
        adreno_dir / 'NativeAdrenoSmmuContext.cpp',
        adreno_dir / 'NativeAdrenoSmmuMemory.cpp',
        adreno_dir / 'NativeAdrenoVm.cpp',
        adreno_dir / 'NativeAdrenoSubmit.cpp',
        adreno_dir / 'NativeAdrenoPreempt.cpp',
        adreno_dir / 'NativeAdrenoUserClient.cpp',
        adreno_dir / 'NativeAdrenoPublish.cpp',
        a840_dir / 'NativeAdrenoGpuContext.cpp',
        a840_dir / 'NativeAdrenoCpInit.cpp',
        a840_dir / 'NativeAdrenoIrq.cpp',
        a840_dir / 'NativeAdrenoTimer.cpp',
        a840_dir / 'NativeAdrenoRing.cpp',
        a840_dir / 'IcelandGpuPower.cpp',
    ]
    # Stage patched copies of NativeAdrenoSubmit.cpp / NativeAdrenoPublish.cpp without mutating upstream drivers/Adreno740.
    # Both iceland-gpuhang-mode=2 (IcelandGpuHang.h) and lost-fence reporting default OFF unless opted in via boot-arg.
    patched_dir = objs_dir / 'patched'
    patched_dir.mkdir(parents=True, exist_ok=True)

    publish = (adreno_dir / 'NativeAdrenoPublish.cpp').read_text()
    publish_edits = (
        ('    if(type!=NativeAdrenoPluginOpenType) {\n        connection->release();\n',
         '    if(type!=NativeAdrenoPluginOpenType) {\n'
         '        if(attach_state==1) {connection->stop(provider);connection->detach(provider);}\n'
         '        connection->release();\n'),
        ('    if(refusal) {\n        connection->release();\n',
         '    if(refusal) {\n'
         '        if(attach_state==1) {connection->stop(provider);connection->detach(provider);}\n'
         '        connection->release();\n'),
        ('    if(poisoned)flags|=NativeAdrenoStatusPoisoned;\n',
         '    if(poisoned || iceland_gpu_hang_ask(g.clock.now_us?g.clock.now_us(g.clock.cookie):0))flags|=NativeAdrenoStatusPoisoned;\n'),
        ('static void publishSharedStatus()\n',
         'extern "C" {bool iceland_gpu_hang_ask(uint64_t now_us);unsigned iceland_gpu_hang_tries(void);}\n'
         'static bool icelandClosePause() {IOLockUnlock(g.lock);IOSleep(10);IOLockLock(g.lock);waitRetireIdleLocked();return true;}\n'
         'static void publishSharedStatus()\n'),
        ('        status=core_->releaseAll(&g.clock,2000000);\n',
         '        unsigned tries=iceland_gpu_hang_tries();\n'
         '        do status=core_->releaseAll(&g.clock,tries>1?500000:2000000);\n'
         '        while(status==kIOReturnTimeout && --tries && icelandClosePause() && live_);\n'),
        ('        if(!status && space_)status=g.submit->forgetVm(space_->vm(),&g.clock,2000000);\n',
         '        if(!status && space_)do status=g.submit->forgetVm(space_->vm(),&g.clock,tries>1?500000:2000000);\n'
         '        while(status==kIOReturnTimeout && --tries && icelandClosePause() && live_ && space_);\n'),
    )
    for old_text, new_text in publish_edits:
        require(publish.count(old_text) == 1, f'NativeAdrenoPublish.cpp anchor changed: {old_text!r}')
        publish = publish.replace(old_text, new_text)
    patched_publish = patched_dir / 'NativeAdrenoPublish.cpp'
    patched_publish.write_text(publish)

    submit = (adreno_dir / 'NativeAdrenoSubmit.cpp').read_text()
    submit_edits = (
        ('extern "C" boolean_t PE_parse_boot_argn(const char *,void *,int);\n',
         'extern "C" boolean_t PE_parse_boot_argn(const char *,void *,int);\n'
         '/* iceland: fences discarded by GPU warm recovery; wait() returns kIOReturnAborted for them. */\n'
         '#include "IcelandGpuHang.h"\n'
         'static uint32_t iceland_lost_fences[256];\n'
         'static unsigned iceland_lost_next,iceland_lost_count;\n'
         'static igh_state iceland_hang;\n'
         'static uint64_t iceland_hang_ask_until;\n'
         'static unsigned iceland_hang_lines;\n'
         'static unsigned icelandHangMode()\n'
         '{\n'
         '    static unsigned mode=~0u;\n'
         '    if(mode==~0u) {\n'
         '        unsigned value=0;\n'
         '        const unsigned chosen=PE_parse_boot_argn("iceland-gpuhang-mode",&value,sizeof value) && value==IGH_MODE_BUSY?IGH_MODE_BUSY:IGH_MODE_OLD;\n'
         '        unsigned seconds=IGH_WORKING_US/1000000u;\n'
         '        if(PE_parse_boot_argn("iceland-gpuhang-long",&seconds,sizeof seconds) && (seconds<1u || seconds>600u))seconds=IGH_WORKING_US/1000000u;\n'
         '        iceland_hang.working_us=uint64_t(seconds)*1000000u;\n'
         '        mode=chosen;\n'
         '        if(mode==IGH_MODE_BUSY)IOLog("iceland-gpu hang: busy-register rule enabled (%us working cap, 0.5s idle)\\n",seconds);\n'
         '    }\n'
         '    return mode;\n'
         '}\n'
         'extern "C" unsigned iceland_gpu_hang_tries(void) {return icelandHangMode()==IGH_MODE_BUSY?unsigned(igh_working_us(&iceland_hang)/500000u)+4u:1u;}\n'
         'extern "C" bool iceland_gpu_hang_ask(uint64_t now_us) {return iceland_hang_ask_until && now_us<iceland_hang_ask_until;}\n'
         'static void icelandHangFinished()\n'
         '{\n'
         '    if(!iceland_hang.armed || !iceland_hang.old_rule || iceland_hang_lines>=64)return;\n'
         '    ++iceland_hang_lines;\n'
         '    IOLog("iceland-gpu hang: fence %u finished after %u ms (%u/%u looks busy, status=0x%08x); old rule would have reset\\n",\n'
         '          iceland_hang.fence+1u,unsigned((iceland_hang.now_us-iceland_hang.armed_us)/1000u),iceland_hang.working,\n'
         '          iceland_hang.looks,iceland_hang.status);\n'
         '}\n'
         'static bool icelandHangJudge(NativeAdrenoRing *ring,uint32_t fence,uint32_t last,uint64_t now)\n'
         '{\n'
         '    uint32_t cp[IGH_CP_WORDS]={},words[NativeAdrenoRingStallWords]={};\n'
         '    if(iceland_hang.armed && fence!=iceland_hang.fence)icelandHangFinished();\n'
         '    if(fence>=last) {igh_rest(&iceland_hang);return false;}\n'
         '    const bool read=!ring->progressState(cp) && !ring->bvProgressState(cp+6) && !ring->stallState(words);\n'
         '    if(!read)for(uint32_t &word:cp)word=0;\n'
         '    const igh_verdict verdict=igh_look(&iceland_hang,now,fence,cp,read?words[0]:0);\n'
         '    if(verdict==IGH_GO_ON)return false;\n'
         '    IOLog("iceland-gpu hang: fence %u hung (%s, %u ms, %u/%u busy, %u moves, status=0x%08x)\\n",\n'
         '          fence+1u,verdict==IGH_HUNG_IDLE?"idle":"working-cap",\n'
         '          unsigned((iceland_hang.now_us-iceland_hang.armed_us)/1000u),iceland_hang.working,iceland_hang.looks,iceland_hang.retries,iceland_hang.status);\n'
         '    igh_rest(&iceland_hang);\n'
         '    return true;\n'
         '}\n'
         'static bool icelandFenceLost(uint32_t fence)\n'
         '{\n'
         '    for(unsigned i=0;i<iceland_lost_count;++i)if(iceland_lost_fences[i]==fence)return true;\n'
         '    return false;\n'
         '}\n'
         'static void icelandNoteLostFence(uint32_t fence)\n'
         '{\n'
         '    if(!fence || icelandFenceLost(fence))return;\n'
         '    iceland_lost_fences[iceland_lost_next]=fence;\n'
         '    iceland_lost_next=(iceland_lost_next+1)%(sizeof iceland_lost_fences/sizeof iceland_lost_fences[0]);\n'
         '    if(iceland_lost_count<sizeof iceland_lost_fences/sizeof iceland_lost_fences[0])++iceland_lost_count;\n'
         '}\n'),
        ('    if(!attached_ || poisoned_)return kIOReturnNotReady;\n'
         '    if(hasRetiringFenceAtOrBefore(fence))return kIOReturnBusy;\n',
         '    if(!attached_ || poisoned_)return kIOReturnNotReady;\n'
         '    if(icelandFenceLost(fence))return kIOReturnAborted;\n'
         '    if(hasRetiringFenceAtOrBefore(fence))return kIOReturnBusy;\n'),
        ('        vm->noteHang(vm!=vm_);out->guilty=vm;\n',
         '        vm->noteHang(vm!=vm_);out->guilty=vm;\n'
         '        icelandNoteLostFence(hung);\n'
         '        if(icelandHangMode()==IGH_MODE_BUSY) {\n'
         '            const uint64_t now=clock && clock->now_us?clock->now_us(clock->cookie):0;\n'
         '            unsigned dropped=0;\n'
         '            if(vm!=vm_ && !guilty->is_ws)for(auto &job:jobs_)\n'
         '                if(job.active && !job.is_ws && job.vm==vm && (int32_t)(job.fence-hung)>0) {\n'
         '                    icelandNoteLostFence(job.fence);job.word_count=0;++dropped;\n'
         '                }\n'
         '            iceland_hang_ask_until=now?now+IGH_ASK_US:~0ull;\n'
         '            IOLog("iceland-gpu hang: dropped fence %u and %u queued job(s) of guilty VM\\n",hung,dropped);\n'
         '        }\n'),
        ('    if(fence!=hang_fence_) {hang_fence_=fence;progress_retries_=0;return kIOReturnSuccess;}\n'
         '    if(fence>=last || madeProgress())return kIOReturnSuccess;\n',
         '    if(icelandHangMode()==IGH_MODE_BUSY) {\n'
         '        hang_fence_=fence;\n'
         '        if(!icelandHangJudge(ring(0),fence,last,clock_now_?clock_now_(clock_cookie_):0))return kIOReturnSuccess;\n'
         '    } else {\n'
         '    if(fence!=hang_fence_) {hang_fence_=fence;progress_retries_=0;return kIOReturnSuccess;}\n'
         '    if(fence>=last || madeProgress())return kIOReturnSuccess;\n'
         '    }\n'),
        ('        const Job *const owner=find(next);\n'
         '        native_adreno_stall_kick[20]=moved;native_adreno_stall_kick[21]=0;\n',
         '        if(!moved && icelandHangMode()==IGH_MODE_BUSY) {\n'
         '            uint32_t words[NativeAdrenoRingStallWords]={};\n'
         '            if(!stalled->stallState(words) && (words[0]&IGH_STATUS_WORKING))moved=16;\n'
         '        }\n'
         '        const Job *const owner=find(next);\n'
         '        native_adreno_stall_kick[20]=moved;native_adreno_stall_kick[21]=0;\n'),
    )
    for old_text, new_text in submit_edits:
        require(submit.count(old_text) == 1, f'NativeAdrenoSubmit.cpp anchor changed: {old_text!r}')
        submit = submit.replace(old_text, new_text)
    patched_submit = patched_dir / 'NativeAdrenoSubmit.cpp'
    patched_submit.write_text(submit)

    cpp_sources = [patched_submit if src.name == 'NativeAdrenoSubmit.cpp'
                   else patched_publish if src.name == 'NativeAdrenoPublish.cpp'
                   else src for src in cpp_sources]
    for src in cpp_sources:
        dst = objs_dir / (src.stem + '.o')
        extra = ('-include', str(a840_dir / 'NativeAdrenoGpuContext.h')) if src.name == 'NativeAdrenoPublish.cpp' else ()
        compile_cpp(src, dst, extra)
        objects.append(dst)

    # 4. Build staged AGXAccelerator against macOS 27.3 (26C5035r) IOGraphicsFamily IOAccelerator ABI
    plan_path = tree / 'scripts/data/ioaccelerator-base-abi-26C5035r.json'
    require(plan_path.is_file(), f'Missing IOAccelerator ABI plan: {plan_path}')
    plan = json.loads(plan_path.read_text())
    require(not plan['operational_overrides'] and plan['instance_bytes'] == 136 and plan['virtual_entries'] == 272,
            'Unexpected macOS 27.3 IOAccelerator base ABI')
    acc_src = adreno_dir / 'NativeAdrenoAccelerator.cpp'
    acc_obj = objs_dir / 'NativeAdrenoAccelerator.o'
    acc_late = objs_dir / 'NativeAdrenoAccelerator.late.o'
    compile_cpp(acc_src, acc_obj)
    raw = acc_obj.read_bytes()
    syms = object_symbols(raw)
    mangled = '13IOAccelerator'
    bindings = {
        f'__ZN{mangled}C2EPK11OSMetaClass': int(plan['protected_compatible_constructor_aliases'][0], 16),
        f'__ZN{mangled}D2Ev': int(plan['nondeleting_destructor'], 16),
        f'__ZN{mangled}10gMetaClassE': int(plan['metaclass'], 16),
    }
    undefined = {n for n, _, k in syms if k == 1 and mangled in n}
    extra = undefined - set(bindings)
    require(not extra and (undefined & set(bindings)), f'Unexpected IOAccelerator imports: {sorted(extra)}')
    slide = int(plan['collection_slide'], 16)
    text, addrs = '.text\n.p2align 2\n', ''
    for name, addr in sorted(bindings.items()):
        if name not in undefined:
            continue
        if name.endswith('gMetaClassE'):
            addrs += f'.globl {name}\n.set {name}, {addr + slide:#x}\n'
        else:
            addrs += f'.globl {name}.original\n.set {name}.original, {addr + slide:#x}\n'
            text += f'.globl {name}\n{name}:\n bti c\n b {name}.original\n'
    (objs_dir / 'acc-bindings.S').write_text(text)
    (objs_dir / 'acc-addresses.S').write_text(addrs)
    assemble(objs_dir / 'acc-bindings.S', objs_dir / 'acc-bindings.o')
    assemble(objs_dir / 'acc-addresses.S', objs_dir / 'acc-addresses.o')
    make_late(objcopy, acc_obj, acc_late, 'NativeAdrenoAccelerator.cpp')
    objects += [acc_late, objs_dir / 'acc-bindings.o', objs_dir / 'acc-addresses.o']

    # 5. Archive into build/adreno740/libAdreno740.a
    archive = out / 'libAdreno740.a'
    archive.unlink(missing_ok=True)
    run(['xcrun', 'ar', 'rcs', str(archive), *map(str, objects)])
    print(f'SUCCESS Adreno840 (OPD2513 pure UniXNU): {len(objects)} objects -> {archive} ({archive.stat().st_size} B)')


if __name__ == '__main__':
    main()
