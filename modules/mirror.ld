/* SPDX-License-Identifier: GPL-3.0-only */
/* BIG SCREEN, the screen-mirror add-on (firmware/dock/hb_module.h "BIG SCREEN", modules/mirror), linked as a module
 * is (tools/hbmod.py: twice, at two bases, for its relocations).
 *   XIP   the image at BASE: the descriptor (an hb_mirror_t) first, code and constants, then .data's load image
 *   MRAM  .data + .bss at HB_MI_RAM: the last 2 KiB of the host's RAM
 * No .ram_text: it runs from flash, in the main loop. */
MEMORY
{
    XIP  (rx)  : ORIGIN = @BASE@, LENGTH = 0x20000
    MRAM (rw)  : ORIGIN = 0x01C17800, LENGTH = 0x800
}
SECTIONS
{
    .text : { KEEP(*(.hb_desc)) *(.text*) *(.rodata*) . = ALIGN(4); _hb_text_end = .; } > XIP
    .data : { . = ALIGN(4); _hb_data_start = .; *(.data*) *(.sdata*) . = ALIGN(4); _hb_data_end = .; } > MRAM AT > XIP
    _hb_data_load = LOADADDR(.data);
    _hb_rt_start = 0x01C04000;                  /* (none: tools/hbmod.py finds it empty) */
    _hb_rt_load = _hb_data_load;
    .bss (NOLOAD) : { . = ALIGN(4); *(.bss*) *(.sbss*) *(COMMON) . = ALIGN(4); _hb_bss_end = .; } > MRAM
    /DISCARD/ : { *(.comment) *(.note*) *(.ram_text*) }
}
