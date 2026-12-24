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

static unsigned char silenceBuffer[kTickSamples];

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
//	Copy audio to sound DMA buffer
//	Write to high-order byte of each word (every other byte)
//	-------------------------------------------------------------------

static void CopyToSoundDMA( unsigned char *source )
{
	Ptr soundBase = *(Ptr *)0x266;		//	SoundBase low-memory global
	int i;
	
	for (i = 0; i < kTickSamples; i++)
	{
		soundBase[i * 2] = source[i];	//	Write to high-order byte only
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
			CopyToSoundDMA( silenceBuffer );
			break;

		case kRunPlay:
			taskElem.gTask.vblCount = 1;
			if (PlaybackGetFrame()!=kFrameReady)
			{
				CopyToSoundDMA( silenceBuffer );
				break;
			}
			sound = PlaybackFrameSound();
			if (sound && gPlaybackBlock->ticks==1)
				CopyToSoundDMA( (unsigned char *)sound->waveBytes );
			else
				CopyToSoundDMA( silenceBuffer );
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
    Ptr soundBase;
    int i;

	//	-------------------------------------------------------------------
	//	Initialize static silence buffer
	//	-------------------------------------------------------------------

	for (i = 0; i < kTickSamples; i++)
	{
		silenceBuffer[i] = 128;		//	DC offset (silence)
	}
	
	//	-------------------------------------------------------------------
	//	Fill sound DMA buffer with silence before enabling sound
	//	-------------------------------------------------------------------
	
	soundBase = *(Ptr *)0x266;		//	SoundBase low-memory global
	
	for (i = 0; i < kTickSamples; i++)
	{
		soundBase[i * 2] = 128;		//	Write silence (DC offset) to high-order byte
	}
	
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
