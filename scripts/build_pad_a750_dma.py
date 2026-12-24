#!/usr/bin/env python3
"""Build the shared GMU DMA context objects selected by the OPD2404 profile."""
import json
import os
from pathlib import Path
import subprocess
import sys

from kernel_target import TRIPLE, check_object


tree = Path(__file__).resolve().parents[1]
kernel = tree / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837"
recipes = {
    ".c": kernel / "bsd/DEVELOPMENT/bsd_init.o.json",
    ".cpp": kernel / "iokit/DEVELOPMENT/IOPlatformExpert.cpo.json",
}
recipes = {suffix: json.loads(path.read_text().strip().rstrip(",")) for suffix, path in recipes.items()}
device = Path(os.environ["UNIXNU_DEVICE"])
sys.path.insert(0, str(device / "scripts"))
from pad_a750_bo_sources import native_bo_sources
from pad_a750_vm_sources import native_vm_sources

upstream = device / "sources/UniXNU"
smmu_pr6 = device / ".cache/pad-metal-linux/opd2404-smmu4k-pr6"
smmu = smmu_pr6 if (smmu_pr6 / "ArmSmmu4KLive.c").exists() else upstream / "kits/ArmSmmu4K"
out = tree / "build/opd2404-a750-dma"
out.mkdir(parents=True, exist_ok=True)
sources = [smmu / f"{name}.c" for name in (
    "ArmSmmu4K", "ArmSmmu4KContext", "ArmSmmu4KMmio", "ArmSmmu4KStreams",
)]
includes = [smmu, tree / ".cache/xnu-work/osfmk"]
assets = {}


def compile_source_view(source, replacements, prefix=""):
    contents = source.read_text()
    for old, replacement in replacements.items():
        new, expected = replacement if isinstance(replacement, tuple) else (replacement, 1)
        if contents.count(old) != expected:
            raise SystemExit(f"Review the updated board inputs in {source.name} at {old}")
        contents = contents.replace(old, new)
    path = out / source.name
    path.write_text(prefix + contents)
    return path


sources.append(compile_source_view(smmu / "ArmSmmu4KProgram.c", {
    """    if(status==ArmSmmu4KStateMismatch && actual.ttbr0_switched) {
        /* When the GPU CP switches TTBR0 asynchronously in-ring (CP_SMMU_TABLE_UPDATE),
         * CB0 TCR/SCTLR can briefly read in a transitional state for a few microseconds.
         * Re-read across a bounded spin before reporting a permanent state mismatch. */
        for(unsigned retry=0;retry<32;++retry) {
            if(io->barrier(io->cookie) || read_image(io,gr1,(size_t)r->context_offset,bank,&r->readback))
                return ArmSmmu4KIoError;
            r->enabled=r->readback.sctlr&1;
            status=ArmSmmu4KValidateContextReadback(&actual,&r->readback);
            if(status!=ArmSmmu4KStateMismatch)break;
        }
    }""":
        """    if(status==ArmSmmu4KStateMismatch && actual.ttbr0_switched) {
        const uint32_t first_tcr=r->readback.tcr;
        const uint32_t first_sctlr=r->readback.sctlr;
        for(unsigned retry=0;retry<32;++retry) {
            if(io->barrier(io->cookie) || read_image(io,gr1,(size_t)r->context_offset,bank,&r->readback))
                return ArmSmmu4KIoError;
            r->enabled=r->readback.sctlr&1;
            status=ArmSmmu4KValidateContextReadback(&actual,&r->readback);
            if(status!=ArmSmmu4KStateMismatch)break;
        }
        if(status==ArmSmmu4KSuccess) {
            __atomic_add_fetch(&opd2404_smmu_observe_diag[12], 1u, __ATOMIC_RELAXED);
            opd2404_smmu_observe_diag[13]=first_tcr;
            opd2404_smmu_observe_diag[14]=first_sctlr;
        }
    }""",
}, "#include <stdint.h>\nvolatile uint32_t opd2404_smmu_observe_diag[15];\n"))


if os.environ.get("UNIXNU_PAD_A750_GMU_FIRMWARE") == "1":
    subprocess.run([sys.executable, device / "scripts/prepare_pad_a750_gmu.py", "--output", out], check=True)
    platform = device / "sources/UniXNU-sm8550-common/kits/Sm8550Platform"
    sheng = device / "sources/UniXNU-sheng/package"
    firmware_kit = upstream / "kits/AdrenoFirmware"
    pm4 = upstream / "kits/AdrenoPM4"
    adreno = Path(os.environ.get("UNIXNU_PAD_ADRENO_SOURCE", upstream / "drivers/Adreno740"))
    includes += [out, platform, firmware_kit, pm4, sheng, adreno, device / "package"]
    # Adreno 750 (gen7_9_0/gen7_9_1) SQE firmware (gen70900_sqe.fw) requires a 4208 KiB
    # preemption context record (4192 KiB + 16 KiB AQE slice, matching stock OnePlus KGSL
    # adreno-gpulist.h ctxt_record_size = 4208 * SZ_1K) and 0x15000 bytes for SQE microcode.
    # Place Ring 1's preemption record at 2 MiB-aligned 0x10600000 so Ring 0 [0x10000000,
    # 0x1041c000) never overlaps Ring 1 and ArmSmmu4K PR#6 can map both with large blocks.
    compile_source_view(adreno / "NativeAdrenoGpuContext.h", {
        "GpuPreemptRecordIova=0x10000000, GpuPreemptRecord1Iova=0x10000000+0x418000,":
            "GpuPreemptRecordIova=0x10000000, GpuPreemptRecord1Iova=0x10600000,",
        "GpuSqeBytes=0x13000,":
            "GpuSqeBytes=0x15000,",
        "GpuPreemptRecordBytes=4192*1024,":
            "GpuPreemptRecordBytes=4208*1024,",
    })
    smmu_live = compile_source_view(smmu / "ArmSmmu4KLive.c", {
        "++r->l2_blocks_mapped;":
            "++r->l2_blocks_mapped;__atomic_fetch_add(&pad_smmu_large_stats[0],1u,__ATOMIC_RELAXED);",
        "++r->l2_blocks_unmapped;":
            "++r->l2_blocks_unmapped;__atomic_fetch_add(&pad_smmu_large_stats[1],1u,__ATOMIC_RELAXED);",
        "++r->l3_contiguous_runs;":
            "++r->l3_contiguous_runs;__atomic_fetch_add(&pad_smmu_large_stats[2],1u,__ATOMIC_RELAXED);",
        "++r->l2_blocks_split;":
            "++r->l2_blocks_split;__atomic_fetch_add(&pad_smmu_large_stats[3],1u,__ATOMIC_RELAXED);",
    }, "#include <stdint.h>\nvolatile uint32_t pad_smmu_large_stats[4]; /* [0]=l2_map, [1]=l2_unmap, [2]=l3_contig64k, [3]=l2_split */\n")
    sources += [smmu_live]
    board_loader = compile_source_view(platform / "ShengGmu.c", {
        "if(now-start>=10000)return ShengGmuTimeout;":
            "if(now-start>=SHENG_GMU_STARTUP_TIMEOUT_US)return ShengGmuTimeout;",
    })
    board_hfi = compile_source_view(firmware_kit / "AdrenoHfi.c", {
        # Gen7 HFI 2.6 GET_VALUE ACKs put the requested value in word 2 and
        # the command status in word 3. Startup commands use the shared ABI.
        "        if(packet[2]) {*error=packet[2];return poison(h,AdrenoHfiFirmwareError);}":
            """        if ((h->pending_header & 255u) == 12u) {
            if (count < 4 || ((header >> 16) & 3u) != 1u ||
                ((packet[1] ^ h->pending_header) & ~(1u << 19)))
                return poison(h, AdrenoHfiCorrupt);
            *error = packet[3];
            payload[0] = packet[2];
            *payload_words = 1;
            complete(); v[10] = (read + padded) & (WORDS - 1); publish();
            h->pending_header = 0;
            return *error ? AdrenoHfiFirmwareError : AdrenoHfiSuccess;
        }
        if(packet[2]) {*error=packet[2];return poison(h,AdrenoHfiFirmwareError);}""",
        "m[1]!=168": "m[1]!=PAD_HFI_TABLE_DWORDS",
        "h->iova+(q+1)*4096": "h->iova+PAD_HFI_RING_DWORD_OFFSET*4+q*4096",
        "v[2]!=(0xa00|q)": "v[2]!=PAD_HFI_QUEUE_TYPE(q)",
        "*data=m+(q+1)*WORDS": "*data=m+PAD_HFI_RING_DWORD_OFFSET+q*WORDS",
        "shared[1]=168": "shared[1]=PAD_HFI_TABLE_DWORDS",
        "v[1]=(uint32_t)iova+(q+1)*4096": "v[1]=(uint32_t)iova+PAD_HFI_RING_DWORD_OFFSET*4+q*4096",
        "v[2]=0xa00|q": "v[2]=PAD_HFI_QUEUE_TYPE(q)",
        "        v[6]=1;v[7]=1;v[8]=1;\n": "",
        "if(read==write) {v[8]=1;publish();return AdrenoHfiEmpty;}": "if(read==write)return AdrenoHfiEmpty;",
        "(packet[1]>>20)==(h->pending_header>>20)":
            "((header>>16)&15)==1 && (packet[1]&~(1u<<19))==(h->pending_header&~(1u<<19))",
    }, '#include "PadA750HfiSource.h"\n')
    sources += [board_loader, platform / "ShengGmuCommandDb.c", sheng / "ShengGmuVotes.c",
                board_hfi, pm4 / "AdrenoPM4.c"]
    sources += [adreno / f"{name}.cpp" for name in ("NativeAdrenoSha256", "NativeAdrenoCpInit",
                                                     "NativeAdrenoRing", "NativeAdrenoPreempt", "NativeAdrenoPwrup")]
    sources += native_bo_sources(adreno, compile_source_view)
    if os.environ.get("UNIXNU_PAD_A750_CLIENT_VM") == "1":
        sources += native_vm_sources(adreno, compile_source_view)
    if os.environ.get("UNIXNU_PAD_A750_GRAPHICS") == "1":
        publish = compile_source_view(adreno / "NativeAdrenoPublish.cpp", {
            "#include <IOKit/IOLib.h>":
                '#include <IOKit/IOLib.h>\n'
                'extern "C" uint64_t opd2404_display_gpu_wait_ticket() __attribute__((weak_import));\n'
                'extern "C" void opd2404_display_gpu_completed(uint64_t, uint32_t, uint32_t) __attribute__((weak_import));',
            "    IOLockUnlock(g.lock);\n}\nvoid fenceCall(":
                """    uint32_t issued = 0, retired = 0;
    const uint64_t ticket = opd2404_display_gpu_wait_ticket ? opd2404_display_gpu_wait_ticket() : 0;
    const bool notify = ticket && opd2404_display_gpu_completed && g.submit->fenceProgress(&issued, &retired, nullptr);
    IOLockUnlock(g.lock);
    if (notify) opd2404_display_gpu_completed(ticket, issued, retired);
}
void fenceCall(""",
            "enum : UInt32 {NativeAdrenoExportMethod=0x7100,NativeAdrenoExportMaxPiece=3968};":
                "enum : UInt32 {NativeAdrenoExportMethod = 0x7100};",
            'extern "C" int boot_log_export_put(uint32_t generation,uint32_t total,uint32_t offset,'
            'const void *data,uint32_t size) __attribute__((weak_import));\n': "",
            """        struct Piece {uint32_t generation,total,offset,bytes;};
        char caller[20]={};proc_selfname(caller,sizeof caller);
        Piece piece{};
        if(input && input_size>=sizeof(piece))memcpy(&piece,input,sizeof(piece));
        const bool valid=!output_size && input && input_size>=sizeof(piece) && piece.bytes && piece.bytes<=NativeAdrenoExportMaxPiece &&
            input_size==sizeof(piece)+piece.bytes && isRenderServer(caller,sizeof caller);
        const int stored=valid && boot_log_export_put?boot_log_export_put(piece.generation,piece.total,piece.offset,
            static_cast<const uint8_t *>(input)+sizeof(piece),piece.bytes):-1;
        if(stored) {native_adreno_export_stats[1]=native_adreno_export_stats[1]+1;return kIOReturnBadArgument;}
        native_adreno_export_stats[0]=native_adreno_export_stats[0]+1;
        native_adreno_export_stats[2]=piece.generation;native_adreno_export_stats[3]=piece.total;
        return kIOReturnSuccess;""":
                """        // OPD2404 uses its own bounded Boot trace with no cache export area.
        native_adreno_export_stats[1] = native_adreno_export_stats[1] + 1;
        return kIOReturnBadArgument;""",
        })
        # The board consumer and the scheduler use the same lock and Job ABI.
        # Older, non-manifest backends retain their conservative global query.
        alias_stats = {}
        if "surfaceFenceProgress(" in publish.read_text():
            # Keep the exact upstream page index and its synchronization.
            # The three translation units include the same board headers.
            compile_source_view(adreno / "NativeAdrenoGlobalImportIndex.h", {
                "    bool degraded() const { return degraded_; }":
                    '    bool degraded() const { return degraded_; }\n#include "PadDpuImportCheck.inc"',
                "    void release() {": "    void release() {\n        padDpuProofs.invalidate();",
                "        if (!memory || !memory->imported()) return;":
                    ("        if (!memory || !memory->imported()) return;\n        padDpuProofs.invalidate();", 2),
            }, '#include "PadDpuSurface.h"\nextern pad_dpu::ProofCache padDpuProofs;\n')
            compile_source_view(adreno / "NativeAdrenoSubmit.h", {
                "    bool hasPartialImportedAlias() const {return global_imports_.hasPartialAlias();}":
                    """    bool hasPartialImportedAlias() const {return global_imports_.hasPartialAlias();}
    pad_dpu::PageProof padCheckScanout(const PadDpuSurface &key, const uint64_t *ptes) const {
        return global_imports_.padCheckScanout(key, ptes);
    }"""
            })
            compile_source_view(adreno / "NativeAdrenoUserClient.h", {
                "    IOReturn submitInner(const NativeAdrenoAbiSubmitScoped *":
                    "    uint64_t padBlockedSurface_ = 0;\n"
                    "    IOReturn submitInner(const NativeAdrenoAbiSubmitScoped *",
                "    IOReturn cpuMap(const NativeAdrenoAbiBoCpuMap *":
                    "    uint64_t padBlockedSurface() const { return padBlockedSurface_; }\n"
                    "    IOReturn cpuMap(const NativeAdrenoAbiBoCpuMap *",
            })
            compile_source_view(publish, {
                "static native_adreno_scanout::PageIndex gScanoutWriterPages{};": "",
                "        if(gScanoutWriterPages.build(k,ptes) &&\n"
                "           !gScanoutWriterPages.overlaps(memory.spans(),memory.spanCount(),offset,bytes))continue;": "",
                "        IOLockUnlock(g.lock);\n        /* msm's hangcheck_handler":
                    """        if (!checked && !hung && g.submit) {
            uint32_t submitted=0,retired=0,rings[2]={};
            if (g.submit->softwareFenceStatus(&submitted,&retired,rings))
                opd2404_gpu_progress.publish(submitted,retired);
        }
        IOLockUnlock(g.lock);
        /* msm's hangcheck_handler""",
                "static IOReturn runCore(AGXDeviceUserClient *connection,":
                    '#include "PadDpuProducer.inc"\nstatic IOReturn runCore(AGXDeviceUserClient *connection,',
                "        status=dispatchWithScanoutWait(connection->live_,connection->core_,method,input,input_size,output,output_size,lockWait);":
                    "        status=padDispatchProducer(connection->live_,connection->core_,method,input,input_size,output,output_size,lockWait);",
            }, '#include "PadA750Progress.h"\nextern "C" { PadA750Progress opd2404_gpu_progress{}; }\n')
            alias_stats = {
                '#include "NativeAdrenoUserClient.h"':
                    '#include "NativeAdrenoUserClient.h"\n'
                    'extern "C" uint64_t opd2404_scanout_writer(const NativeAdrenoMemory &,uint64_t,uint64_t);',
                "    NativeAdrenoSubmitManifest &snap=submit_manifest_snapshot_;":
                    ("    padBlockedSurface_=0;\n    NativeAdrenoSubmitManifest &snap=submit_manifest_snapshot_;", 2),
                "        if((acc&2u) && !blocked_scanout_surface_ && e->memory.imported())\n"
                "            blocked_scanout_surface_=native_adreno_scanout_writer(e->memory,off_bytes,len_bytes);":
                    ("""        if ((acc&2u) && !padBlockedSurface_ && e->memory.imported())
            padBlockedSurface_=opd2404_scanout_writer(e->memory,off_bytes,len_bytes);""", 2),
                "    if(request->wait_fence) {":
                    "    if (manifest && padBlockedSurface_) return kIOReturnBusy;\n    if(request->wait_fence) {",
                "    tally_result=status;":
                    """    if (status==kIOReturnBusy && padBlockedSurface_ &&
        (method==NativeAdrenoMethodSubmitManifest || method==NativeAdrenoMethodSubmitManifestFlex))
        tally.method=UINT32_MAX; // retried within this call before queue submission
    tally_result=status;""",
                "    if(entry->memory.imported())submit_->trackImportedSurfaceMap(&entry->memory);":
                    """    if (entry->memory.imported()) {
        const auto before=submit_->partialImportedAliasPages();
        submit_->trackImportedSurfaceMap(&entry->memory);
        if (submit_->partialImportedAliasPages()>before) {
            auto *counters=opd2404_manifest_diag;
            __atomic_fetch_add(counters+8,1u,__ATOMIC_RELAXED);
            if (!stats_slot_) __atomic_fetch_add(counters+9,1u,__ATOMIC_RELAXED);
            if (entry->memory.bytes()<=4096) __atomic_fetch_add(counters+10,1u,__ATOMIC_RELAXED);
            __atomic_store_n(counters+11,uint32_t(entry->memory.bytes()),__ATOMIC_RELAXED);
            __atomic_store_n(counters+12,uint32_t(permissions),__ATOMIC_RELAXED);
        }
    }"""
            }
            publish.write_text(publish.read_text() + "\n" + (device / "package/PadDpuFence.inc").read_text())
        user_client_src = (adreno / "NativeAdrenoUserClient.cpp").read_text()
        ubwc_legacy_patches = {}
        if "native_adreno_note_ubwc_surface(" not in user_client_src:
            ubwc_legacy_patches = {
                "    if(request->bytes)memcpy(entry->metadata,request->text,request->bytes);\n"
                "    entry->metadata_bytes=request->bytes;\n"
                "    return kIOReturnSuccess;":
                    """    if (entry->imported &&
        ((request->bytes==28u && memcmp(request->text,"UBWC",4)==0) ||
         (request->bytes==20u && memcmp(request->text,"UBW4",4)==0) ||
         (request->bytes==4u && memcmp(request->text,"DPUQ",4)==0)) &&
        (!opd2404_dpu_ubwc_ready || !opd2404_dpu_ubwc_ready())) return kIOReturnUnsupported;
    if (entry->imported && entry->memory.spanCount() &&
        request->bytes == 4u && memcmp(request->text, "DPUQ", 4) == 0) {
        return opd2404_is_dpu_scanout_surface(entry->memory.spans()[0].physical)
            ? kIOReturnSuccess : kIOReturnNotFound;
    }
    if (entry->imported && entry->memory.spanCount() &&
        request->bytes == 28u && memcmp(request->text, "UBWC", 4) == 0) {
        uint64_t compHandle = 0;
        uint32_t meta[4] = {};
        memcpy(&compHandle, request->text + 4, sizeof(compHandle));
        memcpy(meta, request->text + 12, sizeof(meta));
        Entry *comp = find(compHandle);
        if (!comp || comp==entry || comp->unreleasable || !comp->imported || comp->memory.readOnly() ||
            !comp->memory.importedDescriptor() || comp->memory.bytes() < meta[3] ||
            !comp->memory.spanCount() ||
            comp->memory.spans()[0].physical==entry->memory.spans()[0].physical) {
            return kIOReturnBadArgument;
        }
        // Publish the pairing first. A failed registration must preserve
        // the companion's original format and the anchor's metadata.
        if (!opd2404_note_ubwc_companion(entry->memory.spans()[0].physical,
                                         comp->memory.importedDescriptor(),
                                         meta[3], meta[0], meta[1], meta[2]))
            return kIOReturnNoResources;
        if (comp->metadata_bytes == 20u && memcmp(comp->metadata, "UBW4", 4) == 0 &&
            comp->memory.spanCount()) {
            opd2404_clear_ubwc_surface(comp->memory.spans()[0].physical);
        }
        memcpy(comp->metadata, "UBWC", 4);
        comp->metadata_bytes = 4u;
        return kIOReturnSuccess;
    }
    if (entry->imported && ((entry->metadata_bytes==20u && !memcmp(entry->metadata,"UBW4",4)) ||
                            (entry->metadata_bytes==4u && !memcmp(entry->metadata,"UBWC",4)))) {
        return entry->metadata_bytes==request->bytes && !memcmp(entry->metadata,request->text,request->bytes)
            ? kIOReturnSuccess : kIOReturnBusy;
    }
    if (request->bytes == 20u && memcmp(request->text, "UBW4", 4) == 0) {
        uint32_t meta[4] = {};
        memcpy(meta, request->text + 4, sizeof(meta));
        if (!entry->imported || entry->memory.readOnly() || !entry->memory.spanCount() ||
            meta[3]>entry->memory.bytes()) return kIOReturnBadArgument;
        if (!opd2404_note_ubwc_surface(entry->memory.spans()[0].physical,
                                     meta[3],meta[0],meta[1],meta[2])) return kIOReturnNoResources;
    }
    if (request->bytes) memcpy(entry->metadata, request->text, request->bytes);
    entry->metadata_bytes = request->bytes;
    return kIOReturnSuccess;""",
                "    const size_t bytes=entry->memory.bytes();\n"
                "    const IOReturn release=freed_pages_?entry->memory.releaseSystemInto(freed_pages_):entry->memory.release();":
                    """    if (entry->imported && entry->metadata_bytes == 20u &&
        memcmp(entry->metadata, "UBW4", 4) == 0 && entry->memory.spanCount()) {
        opd2404_clear_ubwc_surface(entry->memory.spans()[0].physical);
    } else if (entry->imported && entry->metadata_bytes == 4u &&
        memcmp(entry->metadata, "UBWC", 4) == 0 && entry->memory.importedDescriptor()) {
        opd2404_clear_ubwc_by_companion(entry->memory.importedDescriptor());
    }
    const size_t bytes=entry->memory.bytes();
    const IOReturn release=freed_pages_?entry->memory.releaseSystemInto(freed_pages_):entry->memory.release();""",
            }
        user_client = compile_source_view(adreno / "NativeAdrenoUserClient.cpp", {
            **alias_stats,
            **ubwc_legacy_patches,
            "        native_adreno_import_rw_coherent=on?1u:0u;":
                "        native_adreno_import_rw_coherent=on;",
            "        (importRwCoherentAllowed()?NativeAdrenoParamsImportRwCoherent:0u)|\n        NativeAdrenoParamsImportUncachedProbe;":
                "        // Keep client ExternalIoSurface RW imports on explicit NC-OS + dc cvac/civac\n"
                "        // maintenance: both WB-IS client IOSurface RW (ImportRwCoherent) and skipping\n"
                "        // userspace cache maintenance on WCOMB-tagged CA Whippet Drawables\n"
                "        // (ImportUncachedProbe for non-compositor clients) leave 16px/128B stale\n"
                "        // stripes in Proxifier tables/logs. Compositor (stats_slot_==0) keeps\n"
                "        // ImportUncachedProbe for zero-clean scanout, and non-IOSurface\n"
                "        // ResourceKind::Buffer (newBufferWithBytesNoCopy:) keeps WB-IS.\n"
                "        ((importRwCoherentAllowed() && native_adreno_import_rw_coherent>=2u)?NativeAdrenoParamsImportRwCoherent:0u)|\n"
                "        (stats_slot_==0u?NativeAdrenoParamsImportUncachedProbe:0u);",
            "        if(!importRwCoherentAllowed() || entry->memory.ownerUncached() || request->shareability!=3u)":
                "        if(!(importRwCoherentAllowed() ||\n"
                "             padGpuSnoopsRwHostImport(&entry->memory, permissions, request->writeback, request->shareability)) ||\n"
                "           entry->memory.ownerUncached() || request->shareability!=3u)",
            "const bool coherent=(entry->memory.imported() && native_adreno_io_coherent && !(permissions&2u)) || (!entry->memory.imported() && ownedCoherent());":
                "const bool wantPrivateNonCoh = !entry->memory.imported() && ownedCoherent() &&\n"
                "        entry->memory.system() && !entry->memory.writeCombined() &&\n"
                "        entry->memory.poolGrant() != nullptr &&\n"
                "        request->writeback == 0u && request->shareability == 2u;\n"
                "    if (wantPrivateNonCoh && !padCleanInvalidatePrivatePoolBo(&entry->memory))\n"
                "        return kIOReturnIOError;\n"
                "    bool coherent = padGpuSnoopsReadImport(&entry->memory, permissions) ||\n"
                "        padGpuSnoopsRwHostImport(&entry->memory, permissions, request->writeback, request->shareability) ||\n"
                "        (!wantPrivateNonCoh && ownedCoherent() && entry->memory.system() && !entry->memory.writeCombined());\n"
                "    // If an imported RW buffer explicitly asked for WB inner-shareable coherence\n"
                "    // and could not be qualified (e.g. uncached/pool pages), reject so userspace\n"
                "    // falls back to explicit non-coherent maintenance without silent mismatch.\n"
                "    if (!coherent && entry->memory.imported() && (permissions & 2u) &&\n"
                "        request->writeback == 1u && request->shareability == 3u)\n"
                "        return kIOReturnBadArgument;",
            "    const IOReturn status=vm_->map(&entry->memory,0,request->iova,permissions,\n"
            "        coherent?1u:request->writeback,coherent?3u:request->shareability,&handle);":
                """    IOReturn status=vm_->map(&entry->memory,0,request->iova,permissions,
        coherent?1u:request->writeback,coherent?3u:request->shareability,&handle);
    // An existing alias may require the caller's original cache class.
    if (status == kIOReturnBadArgument && !handle && !vm_->poisoned() && coherent &&
        entry->memory.imported() && !entry->memory.readOnly() &&
        (request->writeback != 1 || request->shareability != 3)) {
        coherent = false;
        status = vm_->map(&entry->memory, 0, request->iova, permissions,
                          request->writeback, request->shareability, &handle);
    }""",
            "entry->mapped=handle;entry->iova=request->iova;entry->mapped_state=true;":
                """entry->mapped=handle;entry->iova=request->iova;entry->mapped_state=true;
    if (coherent && entry->memory.imported()) {
        __atomic_fetch_add(&opd2404_snooped_imports[0], 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&opd2404_snooped_imports[1], entry->memory.bytes(), __ATOMIC_RELAXED);
        if (!entry->memory.readOnly())
            __atomic_fetch_add(&opd2404_snooped_imports[2], entry->memory.bytes(), __ATOMIC_RELAXED);
    }""",
        }, '#include "PadA750NativePage.h"\n#include "NativeAdrenoMemory.h"\n'
           'extern "C" bool opd2404_dpu_ubwc_ready(void) __attribute__((weak_import));\n'
           'extern "C" uint32_t opd2404_manifest_diag[14];\n')
        manifest_stats = {}
        if "surfaceFenceProgress(" in publish.read_text():
            manifest_stats = {
                "    native_adreno_stall_capture_status=uint32_t(captured);":
                    """    native_adreno_stall_capture_status=uint32_t(captured);
    if (!captured && !pending && opd2404_cp_stall_cursor)
        opd2404_cp_stall_cursor(next,words,NativeAdrenoRingStallWords);""",
                "    out->fence=hung;":
                    """    out->fence=hung;
    // Save identifiers, timing and queue state before the recovery hook
    // retires the failed job. Read no extra MMIO on the restart path.
    {
        auto *r=opd2404_stall_job;
        const auto now=clock && clock->now_us ? clock->now_us(clock->cookie) : 0;
        r[0]=hung; r[1]=stranded; r[2]=guilty ? uint32_t(guilty->owner) : 0;
        r[3]=guilty ? guilty->is_ws : 0;
        r[4]=guilty && guilty->submit_us && now>guilty->submit_us ? now-guilty->submit_us : 0;
        r[5]=guilty ? guilty->ring : 0; r[6]=guilty ? guilty->queue : 0;
        r[7]=guilty ? guilty->ib_bytes : 0; r[8]=guilty ? guilty->count : 0;
        r[9]=guilty ? guilty->write_count : 0; r[10]=guilty ? guilty->replays : 0;
        r[11]=guilty ? guilty->context : 0;
    }""",
                "    recordSurfaceWrites(job->writes,job->write_count,job->writes_complete);":
                    """    auto *d = opd2404_manifest_diag;
    __atomic_fetch_add(d,1u,__ATOMIC_RELAXED);
    if (!pending_manifest_.has_manifest) __atomic_fetch_add(d+1,1u,__ATOMIC_RELAXED);
    else if (!pending_manifest_.complete) {
        __atomic_fetch_add(d+2,1u,__ATOMIC_RELAXED);
        __atomic_fetch_or(d+3,pending_manifest_.reasons,__ATOMIC_RELAXED);
    } else if (!job->writes_complete) __atomic_fetch_add(d+4,1u,__ATOMIC_RELAXED);
    else {
        __atomic_fetch_add(d+5,1u,__ATOMIC_RELAXED);
        if (job->write_count > __atomic_load_n(d+6,__ATOMIC_RELAXED))
            __atomic_store_n(d+6,job->write_count,__ATOMIC_RELAXED);
    }
    if (hasPartialImportedAlias()) __atomic_fetch_add(d+7,1u,__ATOMIC_RELAXED);
    __atomic_store_n(d+13,uint32_t(partialImportedAliasPages()),__ATOMIC_RELAXED);
    if (opd2404_dpu_note_write) {
        if (!job->writes_complete) opd2404_dpu_note_write(0);
        for (uint8_t i=0; i<job->write_count; ++i)
            opd2404_dpu_note_write(job->writes[i].first_pa);
    }
    recordSurfaceWrites(job->writes,job->write_count,job->writes_complete);"""
            }
        submit = compile_source_view(adreno / "NativeAdrenoSubmit.cpp", {
            **manifest_stats,
            "    const uint32_t number=(value=base)+1;":
                "    const uint32_t number=(value=base)+1;\n"
                "    const uint64_t padIssuedAt = opd2404_job_start_tick();",
            "    job->context=target->context();":
                "    opd2404_job_issued(value, padIssuedAt);\n    job->context=target->context();",
            "        noteJobTime(job,stamped,start,end);":
                "        opd2404_job_retired(job.fence, stamped, start, end, job.replays);\n"
                "        noteJobTime(job,stamped,start,end);",
        }, '#include <stdint.h>\nextern "C" { uint32_t opd2404_manifest_diag[14]; }\n'
           'extern "C" { uint64_t opd2404_stall_job[12]; }\n'
           'extern "C" void opd2404_cp_stall_cursor(uint32_t,uint32_t *,unsigned) __attribute__((weak_import));\n'
           'extern "C" void opd2404_dpu_note_write(uint64_t) __attribute__((weak_import));\n'
           'extern "C" uint64_t opd2404_job_start_tick();\n'
           'extern "C" void opd2404_job_issued(uint32_t, uint64_t);\n'
           'extern "C" void opd2404_job_retired(uint32_t, uint32_t, uint64_t, uint64_t, uint32_t);\n')
        sources += [publish, user_client, submit, adreno / "NativeAdrenoTimer.cpp"]
        subprocess.run([sys.executable, device / "scripts/build_pad_a750_accelerator.py", tree], check=True)
    sources += [firmware_kit / f"{name}.c" for name in ("AdrenoFirmware", "AdrenoHfiStartup", "AdrenoHfiVotes")]
    inputs = json.loads((out / "a750-gmu-inputs.json").read_text())
    assets = {"pad_a750_gmu_image": device / inputs["firmware"]["path"],
              "pad_a750_sqe_image": device / inputs["sqe_firmware"]["path"],
              "pad_a750_zap_image": device / inputs["signed_zap"]["asset"]["path"]}
objects = []
for source in sources:
    record = recipes[source.suffix]
    dest = out / f"{source.stem}.o"
    arguments = iter(record["arguments"])
    command = []
    for argument in arguments:
        if argument == record["file"]:
            command.append(str(source))
        elif argument == "-o":
            next(arguments)
            command.extend(("-o", str(dest)))
        elif argument in ("-MF", "-MJ", "-MT", "-MQ"):
            next(arguments)
        elif argument not in ("-MD", "-MP"):
            command.append(argument)
    for include in includes:
        command.extend(("-I", str(include)))
    compiled = subprocess.run(command, cwd=record["directory"], capture_output=True, text=True)
    log = dest.with_suffix(".log")
    log.write_text(compiled.stdout + compiled.stderr)
    if compiled.returncode:
        raise SystemExit(f"{source.name} failed to compile. See {log}\n{compiled.stderr[-3000:]}")
    check_object(dest.read_bytes(), source.name)
    objects.append(dest)
if assets:
    assembly, dest = out / "PadA750GmuFirmware.S", out / "PadA750GmuFirmware.o"
    lines = [".section __DATA,__data"]
    for name, path in assets.items():
        lines.extend([".p2align 14", f".globl _{name}", f"_{name}:",
                      f".incbin {json.dumps(str(path))}", f"L{name}_end:", ".p2align 3",
                      f".globl _{name}_size", f"_{name}_size:", f".quad L{name}_end - _{name}"])
    assembly.write_text("\n".join([*lines, ""]))
    subprocess.run(["xcrun", "clang", "-target", TRIPLE, "-c", assembly, "-o", dest], check=True)
    objects.append(dest)
archive = out / "libPadA750Dma.a"
archive.unlink(missing_ok=True)
subprocess.run(["xcrun", "ar", "rcs", archive, *objects], check=True)
