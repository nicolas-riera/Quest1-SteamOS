/* guest_a64_math.c as one piece that runs wherever it is put: the code, its constants behind it.
 * SPDX-License-Identifier: GPL-3.0-or-later */
SECTIONS {
  . = 0;
  .text : { *(.text .text.*) . = ALIGN(16); *(.rodata .rodata.*) . = ALIGN(4); }
  /DISCARD/ : { *(.comment .note.* .eh_frame*) }
}
