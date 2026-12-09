ENTRY(Reset_Handler)
MEMORY {
  flash (rx) : ORIGIN = 0x08000000, LENGTH = 256K
  ram (rw) : ORIGIN = 0x20000000, LENGTH = 48K
}
SECTIONS {
  .vectors : { KEEP(*(.vectors)) } >flash
  .text : { *(.text*) *(.rodata*) } >flash
  .bss (NOLOAD) : { *(.bss*) *(COMMON) } >ram
  .data : { *(.data*) } >ram
  ASSERT(SIZEOF(.data) == 0, "startup expects no initialized RAM")
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) }
}
