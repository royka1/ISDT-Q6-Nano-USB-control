/* Rescue key: hold both keys while plugging in, and the charger enters its
   update mode instead of starting. See targets.py for the addresses. */
.syntax unified
.thumb

/* Replaces the call of the stock port set-up, early in the start-up. */
.section .hook,"ax"
bl rescue

.section .rescue,"ax"
.thumb_func
rescue:
    push {r4,lr}
    bl FN_port_setup        /* the replaced call, it also sets up both keys */
    movw r4,#0xffff
1:  bl FN_left_released     /* 0 while the key is down */
    cbnz r0,2f
    bl FN_right_released
    cbnz r0,2f
    subs r4,#1
    bne 1b
    /* Both keys were down every single time: do what the USB command F0 AC does. */
    cpsid i
    b.w FN_update_mode      /* sets the bootloader's mark and resets, never returns */
2:  pop {r4,pc}
