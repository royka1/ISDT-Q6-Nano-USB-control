"""Addresses of the two supported firmware images. Both come from the same source code: every routine
listed here is instruction for instruction the same in both, only placed elsewhere."""
from types import SimpleNamespace

Q6NANOB = SimpleNamespace(
    name="Q6nanoB", stock="Q6nanoB-v1.2.0.11.fwd", released="Q6nanoB-v1.2.0.11-usb2.fwd",
    lab="Q6nanoB-remote-lab.bin", cpu="cortex-m4", base=0x4000, end=0x42d00, limit=0x78000,
    digest="3c8482ddb3cfd62d24b3ff5d71fd49c3a51c38010a67f82e9d07463fd99e3cd4",
    # Patched instructions: address and original bytes
    sites={"create": (0x1a094, "01f0f8ff"), "dispatch": (0x1da7a, "a77287e7"),
           "keyboard": (0x267b2, "f7f714fa")},
    # Used by hooks.S and remote.c
    code=dict(original_create=0x1c088, respond=0x1d95a, no_reply=0x1d98e, lock=0x19e68, unlock=0x19e6c,
              close_windows=0x265c4, open_menu=0x2eeaa, save=0x1fc32, draw_row=0x2df8c, draw_text=0x2dfda,
              refresh=0x33002, apply_dc=0x311b6, start_task=0x29334, set_cells=0x1fb76, set_current=0x1f9f0,
              set_target=0x1fa8c, read_key=0x1dbde, get_target=0x197b4, get_current=0x1f91e,
              dc_page=0x33383, task_page=0x29365),
    data=dict(mailbox=0x1ffff000, ticks=0x1fffc330, settings=0x1fff9114, screen=0x1fff94e8,
              displayed=0x1fff952c, menu=0x1fffbf64, menu_open=0x1fff9480, menu_state=0x1fff9484,
              panel=0x1fffc37c, task=0x1fffc994, dc=0x1fffc970),
    # Used by the emulator only
    rescue=None, goto=0x26618, sleep=0x19e78, gui=0x2674a, gui_sleep=0x267a2, usb_init=0x1d748, usb_task=0x1da9a,
    scheduler=0x257ae, init=(0x1a0c0, 0x1a0ca, 0x1fffade4 + 512), trap=0x2589c,
    no_lead=0x1853c, cells=0x184e2, smart=0x184a4, smart2=0x184aa, saved=0x1b6a0,
    key=0x1fffc9b4, battgo=0x1fffb984, control=0x1fffca52, failure=0x1fffa6f4, power=0x1fff94f8,
    power_dc=0x1fffa6f4 + 1432, power_battery=0x1fffa6f4 + 652)

Q6NANO = SimpleNamespace(
    name="Q6nano", stock="Q6nano-v1.1.0.12.fwd", released="Q6nano-v1.1.0.12-usb2.fwd",
    lab="Q6nano-remote-lab.bin", cpu="cortex-m3", base=0x08004000, end=0x0803cd80, limit=0x0803e800,
    digest="483133f4a8ad488388ae23cedac16fbf13622d058cdb11ed79e5b44e1ee8867c",
    sites={"create": (0x0801c234, "02f02cf8"), "dispatch": (0x08020d7a, "a7729de7"), "keyboard": (0x0802681c, "faf795fc")},
    code=dict(original_create=0x0801e290, respond=0x08020c6a, no_reply=0x08020cba, lock=0x0801c118,
              unlock=0x0801c11c, close_windows=0x08026654, open_menu=0x080296ae, save=0x0802097a,
              draw_row=0x08028794, draw_text=0x080287e2, refresh=0x0802e28e, apply_dc=0x08027316,
              start_task=0x08025b28, set_cells=0x080208be, set_current=0x08020746, set_target=0x080207e2,
              read_key=0x0802114a, get_target=0x0801b95c, get_current=0x08020674,
              dc_page=0x0802e5e3, task_page=0x08025b55),
    # Rescue key: replaced call, its original bytes, place for the code. The packed start values end at
    # 0x0803cd03, the rest of the stock image up to its end is unused filler.
    rescue=(0x0801c180, "03f008fa", 0x0803cd10),
    rescue_code=dict(port_setup=0x0801f594, left_released=0x0801f580, right_released=0x0801f58a, update_mode=0x0801e920),
    # The image uses SRAM up to 0x2000946c. The mailbox lies in the same 1 KB, so that memory exists.
    data=dict(mailbox=0x20009780, ticks=0x20008d44, settings=0x200011c0, screen=0x20001194,
              displayed=0x200011a4, menu=0x20008978, menu_open=0x20001184, menu_state=0x20001188,
              panel=0x20008d90, task=0x200093ac, dc=0x20009388, meter=0x20008f00),
    goto=0x080266a8, sleep=0x0801c128, gui=0x080267c8, gui_sleep=0x0802680c, usb_init=0x08020aa0,
    usb_task=0x08020d94, scheduler=0x08023da4, init=(0x0801c260, 0x0801c26a, 0x20007f58), trap=None,
    no_lead=0x0801a714, cells=0x0801a6ba, smart=0x0801a686, smart2=0x0801a68c, saved=0x0801d5c0,
    key=0x200093cc, battgo=0x200084a0, control=0x2000005c, failure=0x20000058, power=0x20000060,
    power_dc=0x20000058 + 0x58c, power_battery=0x20000058 + 0x158)

TARGETS = {t.name: t for t in (Q6NANOB, Q6NANO)}
