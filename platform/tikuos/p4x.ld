/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * p4x.ld - P4X SRAM bootstrap and PSRAM desktop image.
 *
 * The image links into the board-selected span of HP SRAM with a 12 KiB
 * stack at its top; the 64-byte fault record sits below the LP ROM data at
 * 0x5010fa80.  Any other .persistent or .retained section fails the link.
 * Of the 192 KiB of HP SRAM below the image, the upper 64 KiB are a span of
 * the kernel's SRAM tier, whose size does not depend on the image: the DMA
 * rings of the microphone and the speaker come from it.  The lower 128 KiB
 * hold the H.264 decoder's code and tables, the colour conversion, and in
 * the rest a pool for the memory the decoder asks to have inside the chip.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
ENTRY(tiku_esp32p4_reset_handler)


MEMORY {
    VIDEO (rwx) : ORIGIN = 0x4ff20000, LENGTH = 128K
    TIER (rw) : ORIGIN = 0x4ff40000, LENGTH = 64K
    SRAM (rwx) : ORIGIN = 0x4ff50000, LENGTH = 256K
    ASSETS (rwx) : ORIGIN = 0x49800000, LENGTH = 3840K
    ZEROS (rw) : ORIGIN = 0x49bc0000, LENGTH = 1280K
    FAULT (rw) : ORIGIN = 0x5010fa40, LENGTH = 64
}
SECTIONS
{
    .video_inside : ALIGN(64) {
        *libtinyh264.a:*(.text* .iram1 .rodata* .srodata*)
        *video_yuv_p4x.o(.text* .rodata*)
        . = ALIGN(64);
    } > VIDEO
    .video_pool (NOLOAD) : ALIGN(64) {
        __video_pool_start = .;
        . += ORIGIN(VIDEO) + LENGTH(VIDEO) - ABSOLUTE(.);
        __video_pool_end = .;
    } > VIDEO
    .surface_assets : ALIGN(64) {
        __assets_start = .;
        *process_io.o(.text* .rodata* .srodata*)
        *tiku_shell*.o(.text* .rodata* .srodata*)
        *tinymcp*.o(.text* .rodata* .srodata*)
        *tiku_mcp*.o(.text* .rodata* .srodata*)
        *surface_app_exports.o(.rodata* .srodata*)
        *tiku_elf32.o(.text* .rodata* .srodata*)
        *app_file.o(.text* .rodata* .srodata*)
        *package-store/kernel/fs/tiku_tfs.o(.text* .rodata* .srodata*)
        *app-store/kernel/fs/tiku_tfs.o(.text.tfs_*held .text.tiku_tfs_hold .text.tiku_tfs_release .text.tiku_tfs_open_w .text.tiku_tfs_commit .text.tiku_tfs_map)
        *app_tlsf.o(.text* .rodata* .srodata*)
        *video_p4x.o(.text* .rodata* .srodata*)
        *video_yuv_p4x.o(.text* .rodata*)
        *tiku_jpeg_arch.o(.text* .p4.xip.text .rodata* .srodata*)
        *libtinyh264.a:*(.text* .iram1 .rodata* .srodata* .data* .sdata*)
        *tiku_posix_app_heap.o(.text* .rodata* .srodata*)
        *app_worker.o(.text* .rodata* .srodata*)
        *app_module.o(.text* .rodata* .srodata*)
        *app_descriptor.o(.text* .rodata* .srodata*)
        *editor_basic.o(.text* .rodata* .srodata*)
        *app_catalog.o(.text* .rodata* .srodata*)
        *app_package.o(.text* .rodata* .srodata*)
        *p4x_package_volume.o(.text* .rodata* .srodata*)
        *p4x_packages.o(.text* .rodata* .srodata*)
        *fixture_source.o(.text* .rodata* .srodata*)
        *p4x_store.o(.text* .rodata* .srodata*)
        *libc.a:libc_a-reg*.o(.text* .rodata* .srodata*)
        *libc.a:libc_a-strtod*.o(.text* .rodata* .srodata*)
        *libc.a:libc_a-dtoa.o(.text* .rodata* .srodata*)
        *libc.a:libc_a-mprec.o(.text* .rodata* .srodata*)
        *libc.a:libc_a-strftime.o(.text* .rodata* .srodata*)
        *libc.a:libc_a-svfscanf.o(.text* .rodata* .srodata*)
        *libc.a:libc_a-svfiscanf.o(.text* .rodata* .srodata*)
        *libm.a:*(.text* .rodata* .srodata*)
        *basic_loader.o(.text* .rodata* .srodata*)
        *diagnostics.o(.text* .rodata* .srodata*)
        *tiku_basic.o(.text* .rodata* .srodata*)
        *tiku_console.o(.text* .rodata* .srodata*)
        *console_io.o(.text* .rodata* .srodata*)
        *terminal_io.o(.text* .rodata* .srodata*)
        /* SHA-256 stays in SRAM: the boot checks this section with it. */
        *tiku_crypto.o(.text.tiku_crypto_aead_* .text.aead_* .text.aes_key_ok)
        *tiku_crypto_sw_hash.o(.text.tiku_crypto_sw_sha512_blocks)
        *tiku_crypto_mac.o(.text* .rodata* .srodata*)
        *tiku_crypto_sw_aes.o(.text* .rodata* .srodata*)
        *tiku_crypto_sw_chacha.o(.text* .rodata* .srodata*)
        *tiku_crypto_sw_pk.o(.text* .rodata* .srodata*)
        *tiku_crypto_ec.o(.text* .rodata* .srodata*)
        *tiku_crypto_x25519.o(.text* .rodata* .srodata*)
        *tiku_crypto_rsa.o(.text* .rodata* .srodata*)
        *tiku_kits_crypto_p256.o(.text* .rodata* .srodata*)
        *tiku_kits_crypto_p384.o(.text* .rodata* .srodata*)
        *tiku_kits_crypto_aes128.o(.text* .rodata* .srodata*)
        *tiku_kits_crypto_gcm.o(.text* .rodata* .srodata*)
        *tiku_kits_crypto_hmac.o(.text* .rodata* .srodata*)
        *tiku_kits_crypto_hkdf.o(.text* .rodata* .srodata*)
        *tiku_kits_crypto_x25519.o(.text* .rodata* .srodata*)
        *tiku_kits_crypto_rsa.o(.text* .rodata* .srodata*)
        *tiku_kits_crypto_sha384.o(.text* .rodata* .srodata*)
        *tiku_kits_crypto_tls*.o(.text* .rodata* .srodata*)
        *tiku_kits_crypto_x509*.o(.text* .rodata* .srodata*)
        *tiku_kits_crypto_pbkdf2_sha256.o(.text* .rodata* .srodata*)
        *sync_service.o(.text* .rodata* .srodata*)
        *tikuos/lookup.o(.text* .rodata* .srodata*)
        *radio_link.o(.text* .rodata* .srodata*)
        *wifi_store.o(.text* .rodata* .srodata*)
        *tiku_kits_net_*.o(.text* .rodata* .srodata*)
        *tiku_kits_time*.o(.text* .rodata* .srodata*)
        *tiku_net_*.o(.text* .rodata* .srodata*)
        *p4x_card.o(.text* .rodata* .srodata*)
        *tiku_sd_volume.o(.text* .rodata* .srodata*)
        *tiku_sdcard_arch.o(.text* .rodata* .srodata*)
        *tiku_media_probe.o(.text* .rodata* .srodata*)
        *tiku_fat.o(.text* .rodata* .srodata*)
        *tiku_posix_fat.o(.text* .rodata* .srodata*)
        *tiku_hosted_wifi_arch.o(.text* .rodata* .srodata*)
        *tiku_hosted_wifi_vault.o(.text* .rodata* .srodata*)
        *tiku_vfs_tree_net.o(.text* .rodata* .srodata*)
        *tiku_vfs_tree_wifi.o(.text* .rodata* .srodata*)
        *tiku_rtc.o(.text* .rodata* .srodata*)
        *tiku_persist.o(.text* .rodata* .srodata*)
        *tiku_hog.o(.text* .rodata* .srodata*)
        *tiku_hid_report.o(.text* .rodata* .srodata*)
        *tiku_bt.o(.text* .rodata* .srodata* .data* .sdata*)
        *libsurface_desktop.a:*(.text .text.* .rodata .rodata.* .srodata .srodata.* .data .data.* .sdata .sdata.*)
        . = ALIGN(4);
        __assets_end = .;
    } > ASSETS
    ASSERT(SIZEOF(.surface_assets) <= __p4x_desktop_slot, "desktop payload exceeds its flash range")
    .surface_zero (NOLOAD) : ALIGN(64) {
        __p4x_psram_bss_start = .;
        *tiku_shell_cmd_read.o(.bss* .sbss*)
        *tiku_shell_jobs.o(.bss* .sbss*)
        *tiku_shell_rules.o(.bss* .sbss*)
        *tinymcp*.o(.bss* .sbss* COMMON)
        *tiku_mcp*.o(.bss* .sbss* COMMON)
        *tiku_mcp_tcp.o(.persistent .persistent.*)
        *tiku_nvm_arch.o(.bss.snapshot .bss.mirror)
        *tiku_hog.o(.bss* .sbss* COMMON)
        *editor_basic.o(.bss* .sbss* COMMON)
        *p4x_package_volume.o(.bss* .sbss* COMMON)
        *app_worker.o(.bss* .sbss* COMMON)
        *video_p4x.o(.bss* .sbss* COMMON)
        *p4x_packages.o(.bss* .sbss* COMMON)
        *fixture_source.o(.bss* .sbss* COMMON)
        *p4x_store.o(.bss* .sbss* COMMON)
        *tiku_basic.o(.bss* .sbss* COMMON)
        *tiku_bt.o(.bss* .sbss* COMMON)
        *tiku_hosted_sdio_arch.o(.bss.queues)
        *tiku_hosted_wifi_arch.o(.bss* .sbss* COMMON)
        *tiku_hosted_wifi_vault.o(.bss* .sbss* COMMON)
        *tiku_kits_net_*.o(.bss* .sbss* COMMON)
        *tiku_kits_crypto_tls*.o(.bss* .sbss* COMMON)
        *tiku_kits_crypto_x509*.o(.bss* .sbss* COMMON)
        *tiku_crypto_rsa.o(.bss* .sbss* COMMON)
        *tiku_kits_time*.o(.bss* .sbss* COMMON)
        *tiku_net_*.o(.bss* .sbss* COMMON)
        *tiku_vfs_tree_net.o(.bss* .sbss* COMMON)
        *tiku_vfs_tree_wifi.o(.bss* .sbss* COMMON)
        *data_sources.o(.bss* .sbss* COMMON)
        *sync_service.o(.bss* .sbss* COMMON)
        *radio_link.o(.bss* .sbss* COMMON)
        *wifi_store.o(.bss* .sbss* COMMON)
        *timezone.o(.bss* .sbss* COMMON)
        __surface_psram_bss_start = .;
        *libsurface_desktop.a:*(.bss .bss.* .sbss .sbss.* COMMON)
        __surface_psram_bss_end = .;
        *tiku_proc_vfs.o(.retained .retained.*)
    } > ZEROS
    .text : ALIGN(64) {
        KEEP(*(.text.entry))
        *(.text .text.* .p4.xip.text)
        . = ALIGN(4);
    } > SRAM
    .p4x_hash (TYPE = SHT_PROGBITS) : { __payload_digest = .; BYTE(0); . += 31; } > SRAM
    .process_image : ALIGN(4) {
        tiku_process_image = .;
        KEEP(*(.process_image))
    } > SRAM
    .rodata : ALIGN(4) {
        *(.rodata .rodata.* .srodata .srodata.*)
        . = ALIGN(4);
    } > SRAM
    .data : ALIGN(4) {
        *(.data .data.*)
        __global_pointer$ = . + 0x800;
        *(.sdata .sdata.*)
        . = ALIGN(4);
    } > SRAM
    .bss (NOLOAD) : ALIGN(256) {
        __bss_start = .;
        __uninit_start = .;
        *tiku_bt.o(.persistent .persistent.*)
        *tiku_hog_names.o(.persistent .persistent.*)
        *tiku_rtc.o(.persistent .persistent.*)
        *tiku_hosted_wifi_vault.o(.persistent .persistent.*)
        . = ALIGN(256);
        __uninit_end = .;
        *(.p4.ipc.sdmmc_descriptor .p4.ipc)
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(16);
        __bss_end = .;
    } > SRAM
    .fault_record (NOLOAD) : {
        KEEP(*tiku_fault_arch.o(.retained))
    } > FAULT
    ASSERT(SIZEOF(.fault_record) == 64, "P4 fault record must be 64 bytes")
    .forbidden (NOLOAD) : {
        *(.persistent .persistent.* .retained .retained.*)
    } > SRAM
    __stack = ORIGIN(SRAM) + LENGTH(SRAM);
    __stack_bottom = __stack - 12K;
    __tier_sram_start = ALIGN(__bss_end, 64);
    __tier_sram_end = __stack_bottom;
    __tier_sram_extra_start = ORIGIN(TIER);
    __tier_sram_extra_end = ORIGIN(TIER) + LENGTH(TIER);
    /* The microphone's ring takes 8,704 bytes and the speaker's 9,216. */
    ASSERT(__tier_sram_extra_end - __tier_sram_extra_start >= 20K, "no internal memory for the audio DMA rings")
    ASSERT(__tier_sram_start <= __tier_sram_end, "internal memory tier overlaps stack")
    ASSERT(__bss_end <= __stack_bottom, "P4X kernel overlaps boot stack")
    ASSERT(SIZEOF(.forbidden) == 0, "Unexpected persistent or retained section in P4X desktop image")
    /DISCARD/ : { *(.comment .note .note.*) }
}
