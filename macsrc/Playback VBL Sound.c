//	-------------------------------------------------------------------
//	VBL-driven playback with direct sound DMA writes
//	-------------------------------------------------------------------
//	Writes directly to SoundBase DMA buffer (high-order byte of each word)
//	Bypasses sound driver to avoid cracking on Mac Plus/68030 systems
//	Requires single-tick (370 byte) audio frames
//	-------------------------------------------------------------------

#include "Playback.h"

#define vBase 0xefe1fe
#define vBufB 0

//	-------------------------------------------------------------------
//	INCLUDES
//	-------------------------------------------------------------------

#include <Retrace.h>

//	-------------------------------------------------------------------

#include "Screen.h"
#include "Util.h"
#include "Config.h"
#include "Machine.h"
#include "Keyboard.h"
#include "Buffer.h"

//	-------------------------------------------------------------------
//	Static silence buffer (initialized once at startup)
//	-------------------------------------------------------------------

	//	short, as CopyToSoundDMA needs an even address
static short silenceBuffer[kTickSamples/2];

//	-------------------------------------------------------------------
//	The VBL task
//	We insert that in the VBL task list
//	We have saved the value of A5 in it, so we can access our globals
//	from the VBL code
//	-------------------------------------------------------------------

typedef struct MyTaskElem
{
    long myA5;
    VBLTask gTask;
};

static struct MyTaskElem taskElem;

//	-------------------------------------------------------------------
//	Copy the kTickSamples (370) samples of a tick to the sound DMA buffer,
//	in the high-order byte of each word. The other byte drives the floppy
//	speed on some Macs: leave it alone.
//	movep writes 4 bytes to every other address, which takes about 10
//	cycles per sample, against 66 for a loop in C: 16% of a Plus (#85).
//	source must be even
//	-------------------------------------------------------------------

static void CopyToSoundDMA( unsigned char *source )
{
	asm
	{
		movea.l	source,a0
		movea.l	0x266,a1			;	SoundBase low-memory global
		moveq	#22,d1				;	23 times 16 samples

@loop:
		move.l	(a0)+,d0
		movep.l	d0,0(a1)
		move.l	(a0)+,d0
		movep.l	d0,8(a1)
		move.l	(a0)+,d0
		movep.l	d0,16(a1)
		move.l	(a0)+,d0
		movep.l	d0,24(a1)
		lea		32(a1),a1
		dbra	d1,@loop

		move.w	(a0)+,d0			;	The last 2 samples
		movep.w	d0,0(a1)
	}
}

//	-------------------------------------------------------------------
//	Called at each VBL: puts the frame's sound in the sound DMA buffer,
//	draws the frame, and asks to be called again next tick
//	(this method is only used for single-tick flims)
//	-------------------------------------------------------------------

static pascal void DoFrameWithSound()
{
	FFSynthPtr sound;

		//	Recover the value of A5 for access to global
		//	from the 4 bytes before the VBL entry
    asm
    {
        move.l a5,-(a7)
        move.l -4(a0),a5
    }

	switch (PlaybackEnter( "VBL-SND" ))
	{
		case kRunStop:
				//	vblCount stays at 0: we won't be called again
			break;

		case kRunSilence:
			taskElem.gTask.vblCount = 1;
			CopyToSoundDMA( (unsigned char *)silenceBuffer );
			break;

		case kRunPlay:
			taskElem.gTask.vblCount = 1;
			if (PlaybackGetFrame()!=kFrameReady)
			{
				CopyToSoundDMA( (unsigned char *)silenceBuffer );
				break;
			}
			sound = PlaybackFrameSound();
			if (sound && gPlaybackBlock->ticks==1)
				CopyToSoundDMA( (unsigned char *)sound->waveBytes );
			else
				CopyToSoundDMA( (unsigned char *)silenceBuffer );
			taskElem.gTask.vblCount = gPlaybackBlock->ticks;
			ScreenUncompressFrame( gScreen, (char *)gPlaybackBlock->video->data );
			PlaybackNextFrame();
			break;
	}

	PlaybackLeave();

		//	Restore A5 to the value it had before entry
    asm
    {
       move.l (a7)+,a5
    }
}

//	-------------------------------------------------------------------
//	Initialize silence buffer and enable sound
//	-------------------------------------------------------------------

static void Init( void )
{
    OSErr theError;
    int i;

	//	-------------------------------------------------------------------
	//	Initialize static silence buffer
	//	-------------------------------------------------------------------

	for (i = 0; i < kTickSamples/2; i++)
	{
		silenceBuffer[i] = 0x8080;	//	DC offset (silence)
	}
	
	//	-------------------------------------------------------------------
	//	Fill sound DMA buffer with silence before enabling sound
	//	-------------------------------------------------------------------
	
	CopyToSoundDMA( (unsigned char *)silenceBuffer );
	
	//	-------------------------------------------------------------------
	//	Enable sound via VIA register
	//	BCLR #7, vBase+vBufB  (0 = sound enabled)
	//	-------------------------------------------------------------------
	
	asm
	{
		bclr.b	#7, vBase+vBufB
	}
	
	//	-------------------------------------------------------------------
	//	Install VBL task
	//	-------------------------------------------------------------------
	
    taskElem.gTask.qType = vType;
    taskElem.gTask.vblAddr = DoFrameWithSound;
    taskElem.gTask.vblCount = 1;
    taskElem.gTask.vblPhase = 0;
    taskElem.myA5 = (long)CurrentA5;

	gState = pausedState;

    theError = VInstall( (QElemPtr)&taskElem.gTask );
    assert( theError==noErr, "Failed to install VBL task" );
}

//	-------------------------------------------------------------------
//	Resume playback
//	-------------------------------------------------------------------

static void Resume( void )
{
	gState = playingState;
}

//	-------------------------------------------------------------------
//	Cleanup: disable sound and remove VBL task
//	-------------------------------------------------------------------

static void Dispos( void )
{
	OSErr theError;
	
	//	-------------------------------------------------------------------
	//	Disable sound via VIA register
	//	BSET #7, vBase+vBufB  (1 = sound disabled)
	//	-------------------------------------------------------------------
	
	asm
	{
		bset.b	#7, vBase+vBufB
	}
	
	//	-------------------------------------------------------------------
	//	Remove VBL task
	//	-------------------------------------------------------------------
	
/*
	The VBL task has already been removed because we did not reset
	the vblCount to 1 in the interruption.

	theError = VRemove( (QElemPtr)&taskElem.gTask );
	assert( theError==noErr, "Failed to remove VBL task" );
*/
}

//	-------------------------------------------------------------------
//	Registration function
//	-------------------------------------------------------------------

void PlaybackVBLSoundInit( struct Playback *playback )
{
	playback->init = Init;
	playback->resume = Resume;
	playback->dispos = Dispos;
}
