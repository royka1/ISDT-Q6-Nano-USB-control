SECTIONS {
  .create SITE_create : { *(.create) }
  .dispatch SITE_dispatch : { *(.dispatch) }
  .keyboard SITE_keyboard : { *(.keyboard) }
  .extension EXTENSION : { *(.text*) *(.rodata*) }
  .unexpected : { *(.data* .bss* COMMON) }
  ASSERT(SIZEOF(.unexpected) == 0, "extension must not allocate globals")
  ASSERT(SIZEOF(.extension) <= 0x1000, "extension too large")
}
