.syntax unified
.thumb

.section .create,"ax"
bl reserve
.section .dispatch,"ax"
b.w unknown
.section .keyboard,"ax"
bl read_key

.text
.thumb_func
reserve:
    /* Clear the mailbox, then create the GUI task with its original arguments
       and full 512-word stack. The mailbox is in SRAM the stock image never
       uses, see targets.py. Q6nanoB: data and main stack end at 0x1fffcc68
       (initial SP), and an emulated boot writes nothing above that.
       Word writes come first, so no uninitialised RAM is ever read. */
    ldr ip,=AT_mailbox
    push {r0,r1}
    movs r0,#0
    movs r1,#16
1:  str r0,[ip],#4
    subs r1,#1
    bne 1b
    pop {r0,r1}
    b.w original_create
.thumb_func
unknown:
    /* Dispatcher saves LR and keeps its context in r4. */
    add.w r0,r4,#8
    bl remote_usb
    cmp r0,#0
    bne.w respond
    strb r7,[r4,#10]
    b.w no_reply
.thumb_set original_create,FN_original_create
.thumb_set respond,FN_respond
.thumb_set no_reply,FN_no_reply
