/*
 * sbcclips.S: the canned SBC clips of Bluetooth stage 3 (README "Bluetooth
 * stage 3"), app/sbc/*.sbc made by tools/make-sbc-clips.py from synthesized
 * periodic signals (one period each, so they loop seamlessly). Constant
 * data in .rodata; built on its own by build.sh with the clip directory on
 * the assembler's include path. app/sbcplay.c lists them in sbc_clips.
 */
	.macro	clip name
	.section .rodata.sbc_clip_\name, "a"
	.balign	4
	.global	sbc_clip_\name
	.global	sbc_clip_\name\()_end
	.type	sbc_clip_\name, %object
sbc_clip_\name:
	.incbin	"sbc/\name\().sbc"
sbc_clip_\name\()_end:
	.size	sbc_clip_\name, sbc_clip_\name\()_end - sbc_clip_\name
	.endm

	clip	a441j53		/* 44.1 kHz joint stereo bitpool 53, 320 frames: SBCPLAY */
	clip	t480j53		/* 48 kHz joint stereo bitpool 53, 32 frames */
	clip	t441s32		/* 44.1 kHz stereo bitpool 32, 32 frames */
	clip	t441j26		/* 44.1 kHz joint stereo bitpool 26 with joined subbands */
