SECTIONS {
  . = 0x00010000;
  .flat : {
    *(.ddb)
    *(.text*)
    *(.rdata*)
    *(.rodata*)
    *(.data*)
    *(.bss*)
    *(COMMON)
  }
  /DISCARD/ : {
    *(.eh_frame*)
    *(.comment*)
    *(.note*)
  }
}
