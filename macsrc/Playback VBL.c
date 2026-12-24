//	-------------------------------------------------------------------
//	Silent playback driven by vertical interrupts
//	A VBL task draws each frame, and asks to be called back when the
//	frame's ticks are over
//	-------------------------------------------------------------------

#include "Playback.h"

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
//	Called at each VBL: draws the frame, and asks to be called again
//	when the frame's ticks are over (vblCount)
//	-------------------------------------------------------------------

static pascal void DoFrameSilent()
{
		//	Recover the value of A5 for access to global
		//	from the 4 bytes before the VBL entry
    asm
    {
        move.l a5,-(a7)
        move.l -4(a0),a5
    }

	switch (PlaybackEnter( "VBL" ))
	{
		case kRunStop:
				//	vblCount stays at 0: we won't be called again
			break;

		case kRunSilence:
			taskElem.gTask.vblCount = 1;
			break;

		case kRunPlay:
			taskElem.gTask.vblCount = 1;
			if (PlaybackGetFrame()==kFrameReady)
			{
				taskElem.gTask.vblCount = gPlaybackBlock->ticks;
				ScreenUncompressFrame( gScreen, (char *)gPlaybackBlock->video->data );
				PlaybackNextFrame();
			}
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
//	Installs VBL Handler
//	-------------------------------------------------------------------

static void Init( void )
{
    OSErr theError;
    taskElem.gTask.qType = vType;
    taskElem.gTask.vblAddr = DoFrameSilent;
    taskElem.gTask.vblCount = 1;
    taskElem.gTask.vblPhase = 0;
    taskElem.myA5 = (long)CurrentA5;

	gState = pausedState;

    theError = VInstall( (QElemPtr)&taskElem.gTask );
    assert( theError==noErr, "Failed to install VBL task" );
}

//	-------------------------------------------------------------------
//	VBL handler is removed by just no reseting vblCount in the callback
//	-------------------------------------------------------------------

static void None( void )
{
	//	The task was removed by the gStoppedState (keeping vblCount to 0)
	//	The remove VBL should be used if the task is still pending
}

//	-------------------------------------------------------------------

void PlaybackVBLInit( struct Playback *playback )
{
	playback->init = Init;
	playback->resume = Init;
	playback->dispos = None;
}
