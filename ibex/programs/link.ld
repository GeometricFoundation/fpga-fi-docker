ENTRY(_start)
MEMORY { ram (rwx) : ORIGIN = 0x00100000, LENGTH = 8K }
SECTIONS {
  .text : { *(.init) *(.text*) *(.rodata*) *(.srodata*) } > ram
  .data : { *(.data*) *(.sdata*) *(.bss*) *(.sbss*) *(COMMON) } > ram
  /DISCARD/ : { *(.comment) *(.riscv.attributes) *(.eh_frame*) *(.note*) }
  _stack = ORIGIN(ram) + LENGTH(ram);
}
