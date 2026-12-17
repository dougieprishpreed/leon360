/* leon360: the fiber switch on the Xbox 360 (xSDK). CubeEvil4 runs the game's OS threads as fibers on one host thread
 * (port/src/stack_context.cpp); patches/port/0003 gives it this backend for the Xenon with Boost.Context's interface.
 *
 *   void* l360_jump_fcontext(void* to, void* data, void** from)
 *
 * saves the caller's non-volatile state in a frame on its own stack and resumes the context `to` (the stack pointer
 * that context saved). The resumed side gets `data` as its return value, and the context that switched over is stored
 * through the `from` pointer it saved (or, on a new context's first switch, handed to its entry: l360_fcontext.cpp).
 *
 * The xSDK's GCC keeps 64-bit values in the GPRs although titles run in 32-bit mode, so r14-r31 are saved whole
 * (std/ld). f14-f31, v20-v31, CR and LR are saved too. r2 and r13 are left alone: r13 is the PCR of the core the
 * thread runs on (memory note "xSDK r13 across setjmp"), the same for every fiber of that thread.
 *
 * Frame (512 bytes, 16-byte aligned): 0 back chain, 16 r14..r31, 160 f14..f31, 304 CR, 308 LR, 312 `from`,
 * 320 v20..v31. */
#if defined(LEON360_XSDK) || defined(L360_FCONTEXT_TEST32)
/* L360_FCONTEXT_TEST32: the same switch for a 32-bit PowerPC (the low words of the GPRs), to check it under qemu-ppc,
 * which has no 64-bit CPU in 32-bit mode (tools/test_fcontext.sh) */
#ifdef L360_FCONTEXT_TEST32
#define SAVEG(r, off) stw r,((off)+4)(1)
#define LOADG(r, off) lwz r,((off)+4)(1)
#else
#define SAVEG(r, off) std r,off(1)
#define LOADG(r, off) ld r,off(1)
#endif
	.section .text.l360_jump_fcontext,"ax",@progbits
	.p2align 4
	.globl l360_jump_fcontext
	.type l360_jump_fcontext,@function
l360_jump_fcontext:
	stwu 1,-512(1)
	mflr 0
	stw 0,308(1)
	mfcr 0
	stw 0,304(1)
	stw 5,312(1)
	SAVEG(14, 16)
	SAVEG(15, 24)
	SAVEG(16, 32)
	SAVEG(17, 40)
	SAVEG(18, 48)
	SAVEG(19, 56)
	SAVEG(20, 64)
	SAVEG(21, 72)
	SAVEG(22, 80)
	SAVEG(23, 88)
	SAVEG(24, 96)
	SAVEG(25, 104)
	SAVEG(26, 112)
	SAVEG(27, 120)
	SAVEG(28, 128)
	SAVEG(29, 136)
	SAVEG(30, 144)
	SAVEG(31, 152)
	stfd 14,160(1)
	stfd 15,168(1)
	stfd 16,176(1)
	stfd 17,184(1)
	stfd 18,192(1)
	stfd 19,200(1)
	stfd 20,208(1)
	stfd 21,216(1)
	stfd 22,224(1)
	stfd 23,232(1)
	stfd 24,240(1)
	stfd 25,248(1)
	stfd 26,256(1)
	stfd 27,264(1)
	stfd 28,272(1)
	stfd 29,280(1)
	stfd 30,288(1)
	stfd 31,296(1)
	li 6,320
	stvx 20,1,6
	li 6,336
	stvx 21,1,6
	li 6,352
	stvx 22,1,6
	li 6,368
	stvx 23,1,6
	li 6,384
	stvx 24,1,6
	li 6,400
	stvx 25,1,6
	li 6,416
	stvx 26,1,6
	li 6,432
	stvx 27,1,6
	li 6,448
	stvx 28,1,6
	li 6,464
	stvx 29,1,6
	li 6,480
	stvx 30,1,6
	li 6,496
	stvx 31,1,6

	/* the other context's stack; r6 keeps this one for it */
	mr 6,1
	mr 1,3

	LOADG(14, 16)
	LOADG(15, 24)
	LOADG(16, 32)
	LOADG(17, 40)
	LOADG(18, 48)
	LOADG(19, 56)
	LOADG(20, 64)
	LOADG(21, 72)
	LOADG(22, 80)
	LOADG(23, 88)
	LOADG(24, 96)
	LOADG(25, 104)
	LOADG(26, 112)
	LOADG(27, 120)
	LOADG(28, 128)
	LOADG(29, 136)
	LOADG(30, 144)
	LOADG(31, 152)
	lfd 14,160(1)
	lfd 15,168(1)
	lfd 16,176(1)
	lfd 17,184(1)
	lfd 18,192(1)
	lfd 19,200(1)
	lfd 20,208(1)
	lfd 21,216(1)
	lfd 22,224(1)
	lfd 23,232(1)
	lfd 24,240(1)
	lfd 25,248(1)
	lfd 26,256(1)
	lfd 27,264(1)
	lfd 28,272(1)
	lfd 29,280(1)
	lfd 30,288(1)
	lfd 31,296(1)
	li 7,320
	lvx 20,1,7
	li 7,336
	lvx 21,1,7
	li 7,352
	lvx 22,1,7
	li 7,368
	lvx 23,1,7
	li 7,384
	lvx 24,1,7
	li 7,400
	lvx 25,1,7
	li 7,416
	lvx 26,1,7
	li 7,432
	lvx 27,1,7
	li 7,448
	lvx 28,1,7
	li 7,464
	lvx 29,1,7
	li 7,480
	lvx 30,1,7
	li 7,496
	lvx 31,1,7
	lwz 0,304(1)
	mtcr 0
	lwz 0,308(1)
	mtlr 0
	/* tell the resumed side who switched over */
	lwz 5,312(1)
	cmpwi 5,0
	beq 1f
	stw 6,0(5)
1:	mr 3,4
	addi 1,1,512
	blr
	.size l360_jump_fcontext,.-l360_jump_fcontext

/* A new context's first switch returns here (l360_make_fcontext puts it in the frame's LR): r3 = data, r6 = the
 * context that switched over, r14 = the entry. */
	.section .text.l360_fcontext_trampoline,"ax",@progbits
	.p2align 4
	.globl l360_fcontext_trampoline
	.type l360_fcontext_trampoline,@function
l360_fcontext_trampoline:
	mr 4,3
	mr 3,6
	mr 5,14
	bl l360_fcontext_entry
	trap
	.size l360_fcontext_trampoline,.-l360_fcontext_trampoline
#endif
