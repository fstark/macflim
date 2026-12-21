//	-------------------------------------------------------------------
//	The callback for noisy playback driven by sound interrupts
//	-------------------------------------------------------------------

#include "Playback.h"

//	-------------------------------------------------------------------
//	INCLUDES
//	-------------------------------------------------------------------

#include <Sound.h>

//	-------------------------------------------------------------------

#include "Config.h"
#include "Util.h"
#include "Log.h"
#include "Keyboard.h"
#include "Screen.h"
#include "Machine.h"
#include "Buffer.h"
#include "Mouse.h"

//	-------------------------------------------------------------------

//	-------------------------------------------------------------------
//	Contains 12 ticks of silence (#### TODO: makes that only one)
//	-------------------------------------------------------------------

FFSynthPtr silence;

//	-------------------------------------------------------------------
//	The param block used to send work to the sound driver
//	-------------------------------------------------------------------

static ParamBlockRec pb;

//	-------------------------------------------------------------------
//	Plays a tick of silence
//	-------------------------------------------------------------------

static void DoSilence( ProcPtr callback )
{
	OSErr sound_err;
	assert( silence!=NULL, "Silence buffer unallocated" );
	pb.ioParam.ioRefNum = -4;
	pb.ioParam.ioBuffer = (Ptr)silence;
	pb.ioParam.ioReqCount = 370;
	pb.ioParam.ioCompletion = callback;
	sound_err = PBWrite(&pb, TRUE);
	assert( sound_err==noErr, "DoSilence: PBWrite failed" );
}

//	-------------------------------------------------------------------
//	The nested interuption level, to count reentries
//	-------------------------------------------------------------------

static int gInter = 0;

//	-------------------------------------------------------------------
//	Perf counters
//	-------------------------------------------------------------------

long gPlayedFrames = 0;
long gReentryCount = 0;
long gStalledTicks = 0;
long gSpinCount = 0;

//	-------------------------------------------------------------------
//	Callback to play a frame of sound and display a frame of video
//	-------------------------------------------------------------------

static pascal void DoFrame()
{
	OSErr err;

		//	Find globals for A5
	asm
	{
		move.l a5, -(a7)
		move.l 0x904, a5
	}

	RestoreMouse();

	dlog_str( "CALLBACK #" );
	dlog_int( gPlaybackBlock->frames_left );
	dlog_str( " " );

#ifndef MINI_PLAYER
if (gDebug)
{
	ScreenLogHome( gScreen );
	ScreenLog( gScreen, "%c SND %ld/%ld BUF=%ld", (MachineIsMinimal()?'M':' '), FreeMem(), MachineGetMemory(), BufferGetSize() );
}
#endif

		//	If request to stop, do not play sound, no more callbacks, and notify new state
	if (gState==stopRequestedState)
	{
		gState = stoppedState;
		goto end;	//	So? Sue me.
	}

	if (gState==pauseRequestedState)
	{
		gState=pausedState;
	}

	if (gState==pausedState)
	{
	    DoSilence( (ProcPtr)DoFrame );
		goto end;
	}

	if (gInter==1)
	{
		gReentryCount++;
	    DoSilence( (ProcPtr)DoFrame );
		goto end;
	}

		//	We have displayed all the frames from this block
		//	We can now release the block
	if (gPlaybackBlock->frames_left==0)
	{
			//	Last block done
		if (GetOtherBlock( gPlaybackBlock )->status==blockClosed)
		{
			gPlaybackBlock->status = blockPlayed;
		    DoSilence( (ProcPtr)DoFrame );			//	We still want to be called
		    										//	So the main loop can move us in the stopped state
			goto end;
		}

			//	We want to switch to the other block
		if (GetOtherBlock( gPlaybackBlock )->status==blockReady)
		{
			dlog_str( "\nSWITCHING " );
			gPlaybackBlock->status = blockPlayed;	//	Now, the main loop can start filling this block again
			gPlaybackBlock = GetOtherBlock( gPlaybackBlock );
			gPlaybackBlock->status = blockPlaying;
		}
		else
		{
			dlog_str( " STALLED " );

			//	We have no available blocks
			//	We don't have enough resources
			DoSilence( (ProcPtr)DoFrame );
			gStalledTicks++;
			goto end;
		}
	}

		//	Play one frame of sound
	gPlayedFrames++;

	gInter++;

	pb.ioParam.ioRefNum = -4;
	
	{
		Ptr audio = (Ptr)gPlaybackBlock->sound->data;
		pb.ioParam.ioReqCount = gPlaybackBlock->sound->data_size-8 /* size+header */;
		pb.ioParam.ioCompletion = (ProcPtr)DoFrame;

#ifndef MINI_PLAYER
		if (gMuted)
		{
			audio = (Ptr)silence;
		}
#endif
		if (audio==(Ptr)gPlaybackBlock->video)
		{	//	No sound
			audio = (Ptr)silence;
			pb.ioParam.ioReqCount = 370*gPlaybackBlock->ticks;
		}
		pb.ioParam.ioBuffer = audio;
	}

/*	if (muted)		//	more than 5 ticks of silence are needed...
	{
		register int i;
		register int c = pb.ioParam.ioReqCount;
		register char *p = pb.ioParam.ioBuffer+6;
		for (i=0;i!=c;i++)
			*p++ = 128;
	}
*/
	err = PBWrite(&pb, TRUE);
	ScreenUncompressFrame( gScreen, (char *)gPlaybackBlock->video->data );

		//	Compute next frame
	gPlaybackBlock->frames_left--;
	gPlaybackBlock->sound = NextDataPtrS( gPlaybackBlock->video );
	gPlaybackBlock->ticks = ((short *)gPlaybackBlock->sound)[-1];
	gPlaybackBlock->video = NextDataPtrV( gPlaybackBlock->sound );

	gInter--;

end:

	DrawMouse();

		//	Restore previous A5
	asm
	{
		move.l (a7)+, a5
	}
}


//	-------------------------------------------------------------------
//	Starts sound
//	-------------------------------------------------------------------

static void Init( void )
{
	long i;
	int n = 0;
	int k = 1;

	assert( silence==NULL, "Silence already allocated" );
	silence = (FFSynthPtr)MyNewPtr(2+4+370*12);
//	#### Is this still useful?
	assert( silence!=NULL, "Silence allocation failed" );
	silence->mode = ffMode;
	silence->count = FixRatio(1,1);
	for (i=0;i!=370*12;i++)
		silence->waveBytes[i] = 128;

	gState = pausedState;

	DoFrame();	//	Starts the "pump", in paused state
}

//	-------------------------------------------------------------------
//	Resumes the flim
//	-------------------------------------------------------------------

static void Resume( void )
{
	gState = pausedState;
	DoFrame();
}

//	-------------------------------------------------------------------
//	Dispos resources (the silence)
//	-------------------------------------------------------------------

static void Dispos( void )
{
	assert( silence!=NULL, "Silence unallocated1" );
	MyDisposPtr( silence );
	silence = NULL;
}

//	-------------------------------------------------------------------

void PlaybackSoundInit( struct Playback *playback )
{
	playback->init = Init;
	playback->resume = Resume;
	playback->dispos = Dispos;
}

#ifndef MINI_PLAYER

//	-------------------------------------------------------------------
//	Playback with the Sound Manager double buffer
//	-------------------------------------------------------------------
//	On Macs with the Apple Sound Chip (Mac II, SE/30, LC, Classic II,
//	PowerBooks...), the Sound Driver used above is emulated by the
//	Sound Manager, which starts and stops a sound at each write: one
//	click per frame. SndPlayDoubleBuffer plays continuously instead.
//	Each callback plays one tick (370 samples) and, on the first tick
//	of a frame, draws the frame. Frames of several ticks get their
//	sound one tick at a time.
//	-------------------------------------------------------------------

#include <GestaltEqu.h>

#define kTickSamples 370

static SndChannelPtr sChannel;
static SndDoubleBufferHeader sHeader;
static short sTick;			//	Tick played in the current frame

//	-------------------------------------------------------------------
//	TRUE if the Sound Manager can play double buffers and the Sound
//	Driver is emulated (Apple Sound Chip, or Sound Manager 3, which
//	needs a 68020)
//	-------------------------------------------------------------------

Boolean PlaybackSoundManagerAvailable( void )
{
	long response;
	NumVersion version;
	unsigned char major;

	if (MachineIsMinimal())
		return FALSE;

		//	_SoundDispatch is needed for anything Sound Manager 2
	if (NGetTrapAddress( 0xA800, ToolTrap )==NGetTrapAddress( 0xA89F, ToolTrap ))
		return FALSE;

	version = SndSoundManagerVersion();
	major = *(unsigned char *)&version;
	if (major<2)
		return FALSE;

	if (major>=3)
		return TRUE;

	if (Gestalt( gestaltHardwareAttr, &response )==noErr
		&& (response & (1L<<gestaltHasASC)))
		return TRUE;

	return FALSE;
}

//	-------------------------------------------------------------------

static void FillSilence( SndDoubleBufferPtr buf )
{
	register unsigned char *p = (unsigned char *)buf->dbSoundData;
	register short i;
	for (i=0;i!=kTickSamples;i++)
		*p++ = 128;
}

//	-------------------------------------------------------------------
//	Called by the Sound Manager when a buffer needs filling
//	-------------------------------------------------------------------

static pascal void DoubleBack( SndChannelPtr chan, SndDoubleBufferPtr buf )
{
		//	Find globals for A5
	asm
	{
		move.l a5, -(a7)
		move.l 0x904, a5
	}

	RestoreMouse();

	buf->dbNumFrames = kTickSamples;
	buf->dbFlags |= dbBufferReady;

	if (gDebug)
	{
		ScreenLogHome( gScreen );
		ScreenLog( gScreen, "  SM-SND %ld/%ld BUF=%ld", FreeMem(), MachineGetMemory(), BufferGetSize() );
	}

		//	Request to stop: this is the last buffer
	if (gState==stopRequestedState)
	{
		gState = stoppedState;
		FillSilence( buf );
		buf->dbFlags |= dbLastBuffer;
		goto end;
	}

	if (gState==pauseRequestedState)
		gState = pausedState;

	if (gState==pausedState || gInter==1)
	{
		if (gInter==1)
			gReentryCount++;
		FillSilence( buf );
		goto end;
	}

		//	First tick of a frame: get the frame and draw it
	if (sTick==0)
	{
		if (gPlaybackBlock->frames_left==0)
		{
				//	Last block done
			if (GetOtherBlock( gPlaybackBlock )->status==blockClosed)
			{
				gPlaybackBlock->status = blockPlayed;
				FillSilence( buf );		//	Keep going, so the main loop can stop us
				goto end;
			}

			if (GetOtherBlock( gPlaybackBlock )->status==blockReady)
			{
				gPlaybackBlock->status = blockPlayed;
				gPlaybackBlock = GetOtherBlock( gPlaybackBlock );
				gPlaybackBlock->status = blockPlaying;
			}
			else
			{
					//	Next block not read yet
				gStalledTicks++;
				FillSilence( buf );
				goto end;
			}
		}

		gInter++;
		gPlayedFrames++;
		ScreenUncompressFrame( gScreen, (char *)gPlaybackBlock->video->data );
		gInter--;
	}

		//	One tick of the frame sound
	if ((Ptr)gPlaybackBlock->sound==(Ptr)gPlaybackBlock->video || gMuted)
		FillSilence( buf );
	else
		BlockMove( gPlaybackBlock->sound->data+6+(long)sTick*kTickSamples,
				   buf->dbSoundData, kTickSamples );

		//	Last tick of the frame: move to the next frame
	if (++sTick>=gPlaybackBlock->ticks)
	{
		sTick = 0;
		gPlaybackBlock->frames_left--;
		if (gPlaybackBlock->frames_left!=0)
		{
			gPlaybackBlock->sound = NextDataPtrS( gPlaybackBlock->video );
			gPlaybackBlock->ticks = ((short *)gPlaybackBlock->sound)[-1];
			gPlaybackBlock->video = NextDataPtrV( gPlaybackBlock->sound );
		}
	}

end:

	DrawMouse();

		//	Restore previous A5
	asm
	{
		move.l (a7)+, a5
	}
}

//	-------------------------------------------------------------------
//	Starts playing silence (paused state), with two one-tick buffers
//	-------------------------------------------------------------------

static void SMInit( void )
{
	OSErr err;
	short i;

	sChannel = NULL;
	err = SndNewChannel( &sChannel, sampledSynth, initMono, NULL );
	assert( err==noErr, "SndNewChannel failed" );

	sHeader.dbhNumChannels = 1;
	sHeader.dbhSampleSize = 8;
	sHeader.dbhCompressionID = 0;
	sHeader.dbhPacketSize = 0;
	sHeader.dbhSampleRate = rate22khz;
	sHeader.dbhDoubleBack = DoubleBack;

	for (i=0;i!=2;i++)
	{
		sHeader.dbhBufferPtr[i] = (SndDoubleBufferPtr)MyNewPtr( sizeof(SndDoubleBuffer)+kTickSamples );
		assert( sHeader.dbhBufferPtr[i]!=NULL, "Double buffer allocation failed" );
		sHeader.dbhBufferPtr[i]->dbNumFrames = kTickSamples;
		sHeader.dbhBufferPtr[i]->dbFlags = dbBufferReady;
		FillSilence( sHeader.dbhBufferPtr[i] );
	}

	sTick = 0;
	gState = pausedState;

	err = SndPlayDoubleBuffer( sChannel, &sHeader );
	assert( err==noErr, "SndPlayDoubleBuffer failed" );
}

//	-------------------------------------------------------------------

static void SMResume( void )
{
	gState = pausedState;
}

//	-------------------------------------------------------------------

static void SMDispos( void )
{
	SndDisposeChannel( sChannel, TRUE );
	sChannel = NULL;
	MyDisposPtr( (Ptr)sHeader.dbhBufferPtr[0] );
	MyDisposPtr( (Ptr)sHeader.dbhBufferPtr[1] );
}

//	-------------------------------------------------------------------

void PlaybackSoundManagerInit( struct Playback *playback )
{
	playback->init = SMInit;
	playback->resume = SMResume;
	playback->dispos = SMDispos;
}

#endif
