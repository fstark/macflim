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
	pb.ioParam.ioReqCount = kTickSamples;
	pb.ioParam.ioCompletion = callback;
	sound_err = PBWrite(&pb, TRUE);
	assert( sound_err==noErr, "DoSilence: PBWrite failed" );
}

//	-------------------------------------------------------------------
//	Sound completion routine: called when the previous write is done.
//	Writes the frame's sound (all its ticks at once), then draws the
//	frame. The next completion comes when that sound has played.
//	-------------------------------------------------------------------

static pascal void DoFrame()
{
	FFSynthPtr sound;

		//	Find globals for A5
	asm
	{
		move.l a5, -(a7)
		move.l 0x904, a5
	}

	RestoreMouse();

	switch (PlaybackEnter( "SND" ))
	{
		case kRunStop:
				//	No new write: we won't be called again
			break;

		case kRunSilence:
			DoSilence( (ProcPtr)DoFrame );
			break;

		case kRunPlay:
			if (PlaybackGetFrame()!=kFrameReady)
			{
					//	Keep being called, so the main loop can stop us
				DoSilence( (ProcPtr)DoFrame );
				break;
			}
			sound = PlaybackFrameSound();
			pb.ioParam.ioRefNum = -4;
			pb.ioParam.ioBuffer = (Ptr)(sound ? sound : silence);
			pb.ioParam.ioReqCount = (long)kTickSamples*gPlaybackBlock->ticks;
			pb.ioParam.ioCompletion = (ProcPtr)DoFrame;
			PBWrite( &pb, TRUE );
			ScreenUncompressFrame( gScreen, (char *)gPlaybackBlock->video->data );
			PlaybackNextFrame();
			break;
	}

	PlaybackLeave();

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
	silence = (FFSynthPtr)MyNewPtr(2+4+kTickSamples*12);
//	#### Is this still useful?
	assert( silence!=NULL, "Silence allocation failed" );
	silence->mode = ffMode;
	silence->count = FixRatio(1,1);
	for (i=0;i!=kTickSamples*12;i++)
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
//	Sound Manager 3 emulates the Sound Driver used above by starting and
//	stopping a sound at each write: one click per frame (#66, #55).
//	SndPlayDoubleBuffer plays continuously instead.
//	Sound Manager 2 is fine with the Sound Driver, but can't keep up
//	with one-tick double buffers (827 ticks for 300 on a SE/30 with
//	Sound Manager 2.0.1), so it keeps the Sound Driver.
//	Each callback plays one tick (370 samples) and, on the first tick
//	of a frame, draws the frame. Frames of several ticks get their
//	sound one tick at a time.
//	-------------------------------------------------------------------

static SndChannelPtr sChannel;
static SndDoubleBufferHeader sHeader;
static short sTick;			//	Tick played in the current frame

//	-------------------------------------------------------------------
//	TRUE if Sound Manager 3 or later is installed
//	-------------------------------------------------------------------

Boolean PlaybackSoundManagerAvailable( void )
{
	NumVersion version;
	unsigned char major;

	if (MachineIsMinimal())
		return FALSE;

		//	_SoundDispatch is needed for SndSoundManagerVersion
	if (NGetTrapAddress( 0xA800, ToolTrap )==NGetTrapAddress( 0xA89F, ToolTrap ))
		return FALSE;

	version = SndSoundManagerVersion();
	major = *(unsigned char *)&version;
	return major>=3;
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
//	Fills a buffer with one tick of the current frame. On the frame's
//	first tick, also gets the frame and draws it.
//	-------------------------------------------------------------------

static void PlayTick( SndDoubleBufferPtr buf )
{
	FFSynthPtr sound;

	if (sTick==0)
	{
		if (PlaybackGetFrame()!=kFrameReady)
		{
			FillSilence( buf );		//	Keep going, so the main loop can stop us
			return;
		}
		ScreenUncompressFrame( gScreen, (char *)gPlaybackBlock->video->data );
	}

	sound = PlaybackFrameSound();
	if (sound)
		BlockMove( sound->waveBytes+(long)sTick*kTickSamples, buf->dbSoundData, kTickSamples );
	else
		FillSilence( buf );

	if (++sTick==gPlaybackBlock->ticks)
	{
		sTick = 0;
		PlaybackNextFrame();
	}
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

	switch (PlaybackEnter( "SM-SND" ))
	{
		case kRunStop:
			FillSilence( buf );
			buf->dbFlags |= dbLastBuffer;	//	We won't be called again
			break;

		case kRunSilence:
			FillSilence( buf );
			break;

		case kRunPlay:
			PlayTick( buf );
			break;
	}

	PlaybackLeave();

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
