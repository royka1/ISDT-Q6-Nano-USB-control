SECTIONS {
  .create 0x1a094 : { *(.create) }
  .dispatch 0x1da7a : { *(.dispatch) }
  .keyboard 0x267b2 : { *(.keyboard) }
  .extension 0x42d00 : { *(.text*) *(.rodata*) }
  .unexpected : { *(.data* .bss* COMMON) }
  ASSERT(SIZEOF(.unexpected) == 0, "extension must not allocate globals")
  ASSERT(SIZEOF(.extension) <= 0x1000, "extension too large")
}
