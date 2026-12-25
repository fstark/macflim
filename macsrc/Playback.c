#include "Playback.h"

//	-------------------------------------------------------------------
//	INCLUDES
//	-------------------------------------------------------------------

#include "Config.h"
#include "Machine.h"
#include "Log.h"
#include "Keyboard.h"
#include "Screen.h"
#include "Util.h"
#include "Preferences.h"
#include "Flim.h"
#include "Buffer.h"
#include "Mouse.h"

#include <stdio.h>

//	-------------------------------------------------------------------

struct Playback gPlayback;

//	-------------------------------------------------------------------
//	BLOCK READING FUNCTIONS
//	-------------------------------------------------------------------
//	Functions that manages blocks
//	-------------------------------------------------------------------

//	Dual blocks for read and play

BlockPtr gBlock1;
BlockPtr gBlock2;

//	-------------------------------------------------------------------
//	Utility function for file parsing
//	-------------------------------------------------------------------

unsigned short as2( unsigned char *p );
unsigned short as2( unsigned char *p )
{
	return p[0]*256+p[1];
}

//	-------------------------------------------------------------------

unsigned long as4( unsigned char *p );
unsigned long as4( unsigned char *p )
{
	return as2(p)*65536L+as2(p+2);
}

//	-------------------------------------------------------------------
//	Skips to the next frame data ptr
//	-------------------------------------------------------------------

FrameDataPtr NextDataPtrS( FrameDataPtr ptr )
{
	return (FrameDataPtr)(((char *)ptr)+ptr->data_size+2);
}

FrameDataPtr NextDataPtrV( FrameDataPtr ptr )
{
	return (FrameDataPtr)(((char *)ptr)+ptr->data_size);
}

//	-------------------------------------------------------------------
//	Sync read a block from disk
//	-------------------------------------------------------------------


//	-------------------------------------------------------------------
//	Creates an in-memory block
//	-------------------------------------------------------------------

BlockPtr FlimInitBlock( FlimPtr flim, Ptr block )
{
	BlockPtr blk = (BlockPtr)block;
	blk->status = blockUnused;
	blk->index = -1;
	blk->ticks = 0;
	blk->frames_left = 0;
	blk->sound = blk->video = NULL;
	CheckBlock( NULL, blk );
	return blk;
}

void CheckBlock( FlimPtr flim, BlockPtr blk )
{
	assert( blk->status>=blockUnused && blk->status<=blockClosed, "Block Status" );
//	assert( blk->ticks>=0, "Block Ticks" );
	assert( blk->frames_left>=0, "Block Frames Left" );
//	assert( (char*)blk->sound>=blk->buffer && (char*)blk->sound<blk->buffer+flim->maxBlockSize, "Block Sound" );
//	assert( (char*)blk->video>=blk->buffer && (char*)blk->video<blk->buffer+flim->maxBlockSize, "Block Video" );
}

void FlimReadBlock( FlimPtr flim, long index, BlockPtr blk )
{
	OSErr err;
	long readSize;

#ifdef VERBOSE
	printf( "FlimReadBlock(%ld)\n", index);
#endif

	assert( index>=0 && index<FlimGetBlockCount( flim ), "BlockRead" );
	
	blk->index = index;
	blk->frames_left = FlimGetBlockFrameCount( flim, index );

		//	Block Will be read from disk
	blk->status = blockReading;

	readSize = FlimGetBlockSize( flim, index );
	err = FSRead( FlimGetFileRefNum( flim ), &readSize, blk->buffer );
	assert( err==noErr, "FSRead" );
	assert( readSize==FlimGetBlockSize( flim, index ), "Short read" );

	blk->ticks = *(short *)(blk->buffer);
	blk->sound = (FrameDataPtr)(blk->buffer+2);
	blk->video = NextDataPtrV( blk->sound );

		//	Block is now ready to be played
	blk->status = blockReady;
	
	CheckBlock( flim, blk );
}

//	-------------------------------------------------------------------
//	Moves a block to its next frame
//	-------------------------------------------------------------------

static void BlockNextFrame( BlockPtr blk )
{
	blk->frames_left--;

	if (blk->frames_left==0)
	{
			//	Nothing more in this block: PlaybackGetFrame will switch
		blk->sound = NULL;
		blk->video = NULL;
		blk->ticks = 1;
		return;
	}

	blk->sound = NextDataPtrS( blk->video );
	blk->ticks = ((short *)blk->sound)[-1];
	blk->video = NextDataPtrV( blk->sound );
}

//	-------------------------------------------------------------------
//	Set the block state to playing
//	-------------------------------------------------------------------

void BlockWillPlay( BlockPtr blk );
void BlockWillPlay( BlockPtr blk )
{
	assert( blk->status==blockReady, "BlockWillPlay: block is not ready" );
	blk->status = blockPlaying;
}

//	-------------------------------------------------------------------
//	Set the block state to played
//	-------------------------------------------------------------------

void BlockDidPlay( BlockPtr blk );
void BlockDidPlay( BlockPtr blk )
{
	assert( blk->status==blockPlaying, "BlockDidPlay: block still playing" );
	blk->status = blockPlayed;
}


//	The current block getting played
BlockPtr gPlaybackBlock;

//	-------------------------------------------------------------------
//	SHARED BY THE PLAYBACK METHODS (called at interrupt time)
//	-------------------------------------------------------------------
//	See Playback.h for how a playback method uses them
//	-------------------------------------------------------------------

long gSpinCount = 0;
long gPlayedFrames = 0;
long gReentryCount = 0;
long gStalledTicks = 0;

static short sBusy = 0;		//	Number of playback interrupts running

//	-------------------------------------------------------------------
//	Playback controls (see Playback.h)
//	-------------------------------------------------------------------

	//	Read straight from low memory: no trap call at interrupt time
#define LMKeyMap	((unsigned char *)0x174)	//	KeyMap: one bit per key code
#define LMMBState	(*(unsigned char *)0x172)	//	MBState: $80 when the button is up
#define KeyDown(k)	((LMKeyMap[(k)>>3]>>((k)&7))&1)

	//	Bits of sDown
#define kStopDown		1
#define kPauseDown		2
#define kSkipDown		4
#define kRestartDown	8
#define kBackDown		16
#define kForwardDown	32
#define kDigitDown		64

#ifndef MINI_PLAYER
	//	Key codes of digits 0 to 9
static unsigned char sDigitKeys[10] = { 0x1d, 0x12, 0x13, 0x14, 0x15, 0x17, 0x16, 0x1a, 0x1c, 0x19 };
#endif

	//	Controls down at the previous read. Kept from one playback to the
	//	next, so a key pressed between two flims still counts; all down at
	//	launch, so the click or key that started the flim doesn't
static short sDown = -1;
static ePlayResult sRequest;	//	What the user asked, for the main loop
static Boolean sPaused;			//	Toggled by Space
static Boolean sStopped;		//	The interrupt has stopped
static Boolean sReading;		//	PlaybackReadControls() is running

	//	Position in the flim: the next frame to draw, and its tick
static long sFrame;
static long sTick;
static long sFrameCount;		//	Frames of the flim playing
static Boolean sLooping;		//	The flim starts again after its last frame

	//	Seeking (only if the flim has seek points)
static Boolean sSeekable;
static long sTotalTicks;
static long sSeekTick;			//	Where the user asked to go
static Boolean sSeekForward;

void PlaybackControlsReset( void )
{
	sRequest = kDone;
	sPaused = FALSE;
	sStopped = FALSE;
	sReading = FALSE;
}

void PlaybackReadControls( void )
{
	short down = 0;
	short pressed;
#ifndef MINI_PLAYER
	short digit = -1;
	short i;
#endif

		//	Called by the main loop and by the interrupt. The interrupt can
		//	come in the middle of the main loop's call, never the reverse:
		//	it just skips this read
	if (sReading)
		return;
	sReading = TRUE;

	if (!(LMMBState & 0x80)		//	Mouse button
		|| KeyDown( 0x35 )		//	Esc
		|| KeyDown( 0x0c ))		//	Q
		down |= kStopDown;
#ifndef MINI_PLAYER
	if (KeyDown( 0x32 )			//	`
		|| KeyDown( 0x33 )		//	Backspace
		|| KeyDown( 0x77 ))		//	End
		down |= kStopDown;
	if (KeyDown( 0x31 ))		//	Space
		down |= kPauseDown;
	if (KeyDown( 0x30 )			//	Tab (with Shift: previous)
		|| KeyDown( 0x05 )		//	Right Arrow (plus)
		|| KeyDown( 0x0d ))		//	Left Arrow (plus)
		down |= kSkipDown;
	if (KeyDown( 0x0f )			//	R
		|| KeyDown( 0x24 ))		//	Return
		down |= kRestartDown;
	if (sSeekable)
	{
		if (KeyDown( 0x7b )			//	Left Arrow (ADB)
			|| KeyDown( 0x2b ))		//	,
			down |= kBackDown;
		if (KeyDown( 0x7c )			//	Right Arrow (ADB)
			|| KeyDown( 0x2f ))		//	.
			down |= kForwardDown;
		for (i=0;i!=10;i++)
			if (KeyDown( sDigitKeys[i] ))
			{
				digit = i;
				down |= kDigitDown;
			}
	}
#endif

	pressed = down & ~sDown;	//	Just went down
	sDown = down;

	if (pressed & kStopDown)
		sRequest = kAbort;		//	Wins over any other request
#ifndef MINI_PLAYER
	if (pressed & kPauseDown)
		sPaused = !sPaused;
	if (sRequest==kDone)
	{
		if (pressed & kSkipDown)
			sRequest = KeyDown( 0x38 ) ? kPrevious : kSkip;	//	Shift
		else if (pressed & kRestartDown)
			sRequest = kRestart;
		else if (pressed & (kBackDown|kForwardDown))
		{
				//	10 seconds, a minute with Shift
			long delta = KeyDown( 0x38 ) ? 3600 : 600;

			sSeekForward = (pressed & kForwardDown)!=0;
			sSeekTick = sSeekForward ? sTick+delta : sTick-delta;
			if (sSeekTick<0)
				sSeekTick = 0;
			sRequest = kSeek;
		}
		else if (pressed & kDigitDown)
		{
			sSeekForward = FALSE;
			sSeekTick = sTotalTicks/10*digit;
			sRequest = kSeek;
		}
	}
#endif

	sReading = FALSE;
}

ePlayResult PlaybackRequest( void )
{
	if (sRequest==kDone && gScreen->badCodec)
		return kCodecError;		//	Found when drawing, probably at interrupt time

	return sRequest;
}

void PlaybackFail( void )
{
	sRequest = kError;
	sStopped = TRUE;
}

Boolean PlaybackIsStopped( void )
{
	return sStopped;
}

//	-------------------------------------------------------------------
//	Start of a playback interrupt: what should it do?
//	Always call PlaybackLeave() at the end
//	-------------------------------------------------------------------

eRun PlaybackEnter( const char *name )
{
#ifndef MINI_PLAYER
	if (gDebug)
	{
		ScreenLogHome( gScreen );
		ScreenLog( gScreen, "%c %s %ld/%ld BUF=%ld", (MachineIsMinimal()?'M':' '), name, FreeMem(), MachineGetMemory(), BufferGetSize() );
	}
#endif

	sBusy++;

	if (sBusy==1)
		PlaybackReadControls();	//	Not in a call that interrupted the previous one

	if (gState==stopRequestedState || sRequest==kAbort)
	{
		sStopped = TRUE;
		return kRunStop;
	}

	if (gState==pausedState || sPaused || sRequest!=kDone)
		return kRunSilence;

	if (sBusy>1)
	{
		gReentryCount++;
		return kRunSilence;
	}

	return kRunPlay;
}

void PlaybackLeave( void )
{
	sBusy--;
}

//	-------------------------------------------------------------------
//	Is there a frame to play?
//	When the playing block is finished, switches to the other block,
//	and hands the finished one back to the main loop
//	-------------------------------------------------------------------

eFrame PlaybackGetFrame( void )
{
	BlockPtr next;

	if (gPlaybackBlock->frames_left!=0)
		return kFrameReady;

	next = GetOtherBlock( gPlaybackBlock );

	if (next->status==blockClosed)
	{
		gPlaybackBlock->status = blockPlayed;	//	The main loop is waiting for this
		return kFlimOver;
	}

	if (next->status!=blockReady)
	{
		gStalledTicks++;
		return kFrameStalled;
	}

	gPlaybackBlock->status = blockPlayed;		//	The main loop can read into it again
	gPlaybackBlock = next;
	gPlaybackBlock->status = blockPlaying;
	return kFrameReady;
}

//	-------------------------------------------------------------------
//	The current frame's sound, or NULL if it has none or we are muted
//	-------------------------------------------------------------------

FFSynthPtr PlaybackFrameSound( void )
{
#ifndef MINI_PLAYER
	if (gMuted)
		return NULL;
#endif
		//	A frame without sound has its video right where the sound would be
	if ((Ptr)gPlaybackBlock->sound==(Ptr)gPlaybackBlock->video)
		return NULL;

	return (FFSynthPtr)gPlaybackBlock->sound->data;
}

//	-------------------------------------------------------------------
//	Moves to the next frame of the playing block
//	-------------------------------------------------------------------

void PlaybackNextFrame( void )
{
	gPlayedFrames++;

		//	Where we are in the flim, for seeking (a looping flim starts again)
	sTick += gPlaybackBlock->ticks;
	if (++sFrame==sFrameCount && sLooping)
		sFrame = sTick = 0;

	BlockNextFrame( gPlaybackBlock );
}

//	-------------------------------------------------------------------
//	Wait for a block to be played, or for the user to ask for something
//	Dumps the logs to the console
//	Returns:
//	kDone, kAbort, kSkip, kPrevious or kRestart
//	-------------------------------------------------------------------

ePlayResult BlockWaitPlayed( BlockPtr blk )
{
	short status;
	ePlayResult request;

#ifdef VERBOSE
	printf( "BlockWaitPlayed(%ld)\n", blk->index);
#endif

	for (;;)
	{
		status = blk->status;
		assert( status==blockPlaying || status==blockPlayed, "BlockWaitPlayed: wrong status" );

		exec_log();

#ifndef MINI_PLAYER
		CheckKeys();	//	Mute and debug
#endif
			//	Also read by the interrupt, which may run rarely (paused
			//	on a Sound Driver path), but runs during disk reads
		PlaybackReadControls();
		request = PlaybackRequest();
		if (request!=kDone)
			return request;

		if (status!=blockPlaying)
			return kDone;

		gSpinCount++;
	}
}

//	-------------------------------------------------------------------
//	Returns the first buffer
//	-------------------------------------------------------------------

BlockPtr GetFirstBlock( void )
{
	return gBlock1;
}

//	-------------------------------------------------------------------
//	Returns the other buffer
//	-------------------------------------------------------------------

BlockPtr GetOtherBlock( BlockPtr blk )
{
	if (blk==gBlock1)
		return gBlock2;
	return gBlock1;
}

//	The screen
struct ScreenRecord gScreenRec;
ScreenPtr gScreen; // = &gScreenRec; #### XCMD



short gState;





//	The current block getting read
BlockPtr gReadBlock;


static Boolean TestKey( unsigned char *keys, char k )
{
	return !!((keys[k>>3]>>(k&7))&1);
}

static Boolean ApplyInitialFrameIfPresent( FlimPtr flim )
{
	short w = 0;
	short h = 0;
	Ptr pixels = NULL;
	Size pixelSize = 0;
	Size expectedSize;
	short rowBytes;
	short y;

	if (!FlimReadInitialFrame( flim, &w, &h, &pixels, &pixelSize ))
		return FALSE;

	if (!pixels)
		return FALSE;

	if (w != gScreen->flim_width || h != gScreen->flim_height || (w & 7))
	{
		MyDisposPtr( pixels );
		return FALSE;
	}

	rowBytes = w / 8;
	expectedSize = (Size)rowBytes * h;
	if (pixelSize < expectedSize)
	{
		MyDisposPtr( pixels );
		return FALSE;
	}

	for (y = 0; y < h; ++y)
	{
		my_memcpy( gScreen->baseAddr + (long)y * gScreen->rowBytes,
				   pixels + (long)y * rowBytes,
				   rowBytes );
	}

	MyDisposPtr( pixels );
	return TRUE;
}

#ifndef MINI_PLAYER

//	-------------------------------------------------------------------
//	Draws frames from to to-1 as fast as possible, without sound
//	(playback is stopped: the buffers are free)
//	-------------------------------------------------------------------

static void ReplayFrames( FlimPtr flim, long from, long to )
{
	short skip;
	long index = FlimSeekFrame( flim, from, &skip );
	BlockPtr blk = FlimInitBlock( flim, BufferGet(0) );
	long frame = from;

	while (frame<to)
	{
		FlimReadBlock( flim, index++, blk );
		while (skip--)
			BlockNextFrame( blk );
		skip = 0;

		while (blk->frames_left && frame<to)
		{
			ScreenUncompressFrame( gScreen, (char *)blk->video->data );
			BlockNextFrame( blk );
			frame++;
		}
	}
}

//	-------------------------------------------------------------------
//	Draws the screen at the seek point the user asked for, and returns
//	its frame and tick. FALSE if there is none
//	-------------------------------------------------------------------

static Boolean SeekScreen( FlimPtr flim, long *frame, long *tick )
{
	struct FlimSeek seek;
	Ptr buffer = BufferGet( 1 );

	if (!FlimSeekFind( flim, sSeekTick, sSeekForward, buffer, BufferGetSize(), &seek ))
		return FALSE;

		//	The whole flim is drawn again: take the mouse out of the way
		//	(the caller puts it back)
	RestoreMouse();

	if (seek.dataSize==0)
	{
		if (!ApplyInitialFrameIfPresent( flim ))
			ScreenClearVideo( gScreen );
	}
	else
		ScreenUncompressFrame( gScreen, buffer );

	ReplayFrames( flim, seek.fromFrame, seek.toFrame );

	*frame = seek.toFrame;
	*tick = seek.toTick;
	return TRUE;
}

#endif

//	-------------------------------------------------------------------
//	Plays a file (internal, with loop control)
//	-------------------------------------------------------------------

static ePlayResult PlayFlimInternal( FlimPtr flim, short playback_left, short playback_top, Boolean silent, Boolean loop )
{
	OSErr err;
	short fRefNum;
	long read_size;
	long next_read_size;
	long tick = 0;
	ePlayResult theResult;
	long index;
	struct FlimInfo *flimInfo;
	long startFrame = 0;	//	Frame to start playing at, the screen showing what is before it
	long startTick = 0;
	long startBlock;
	short skip;

	assert( gScreen!=NULL, "Call InitPlayback" );
	
#ifdef SYNCPLAY
	return FlimSyncPlay( flim, playback_left, playback_top );
#endif

	if (!MachineIsBlackAndWhite())
		return kScreenError;

	flimInfo = FlimGetInfo( flim );
	if (!ScreenVideoPrepare( gScreen, playback_left, playback_top, flimInfo->width, flimInfo->height, flimInfo->codecs, FlimGetName( flim ) ))

		return kCodecError;

	//	Hack to check the buffer size
	{
		unsigned char theKeys[16];

		GetKeys( theKeys );
		if (TestKey( theKeys, 0x3a ))	//	Options
		{
			MessageLong( BufferGetSize() );
		}
	}

	theResult = kDone;

	if (!ApplyInitialFrameIfPresent( flim ))
		ScreenClearVideo( gScreen );
	DrawMouse();	//	The mouse has been removed, put it back

#ifndef MINI_PLAYER
	sSeekable = FlimHasSeekPoints( flim );
	sTotalTicks = flimInfo->ticks;
#endif
	sFrameCount = flimInfo->frameCount;
	sLooping = loop;

play_from:
		//	Block of the first frame
	startBlock = FlimSeekFrame( flim, startFrame, &skip );

		//	Allocate block2
	gBlock1 = FlimInitBlock( flim, BufferGet(0) );
	gBlock2 = FlimInitBlock( flim, BufferGet(1) );

		//	We read the first one from disk
	dlog_str( "\nFlimReadBlock(0)\n" );
	exec_log();
	gReadBlock = GetFirstBlock();
	FlimReadBlock( flim, startBlock, gReadBlock );
	while (skip--)
		BlockNextFrame( gReadBlock );
	sFrame = startFrame;
	sTick = startTick;
	
		//	This will be the first playback block
	gPlaybackBlock = gReadBlock;

		//	We read the second block from disk
	gReadBlock = GetOtherBlock( gReadBlock );
	gReadBlock->status = blockPlayed;

		//	Start flim sound
	exec_log();


	if ( silent || MachineIsXL() ||
#ifndef MINI_PLAYER
	PreferenceGetIsPlaybackVBL() ||
#endif
	FlimGetIsSilent( flim ))
	{
		PlaybackVBLInit( &gPlayback );
	}
	else if ( FlimGetIsSingleTick( flim ) && MachineIsPlusOrEarlier() )
	{
		PlaybackVBLSoundInit( &gPlayback );
	}
	else if ( PlaybackSoundManagerAvailable() )
	{
		PlaybackSoundManagerInit( &gPlayback );
	}
	else
	{
		PlaybackSoundInit( &gPlayback );
	}

	{
			//	A seek keeps the pause: one can look at where it went
		Boolean paused = sPaused;

		PlaybackControlsReset();
		if (theResult==kSeek)
			sPaused = paused;
	}
	gPlayback.init();
	gPlaybackBlock->status = blockPlaying;
	gState = playingState;

	tick = TickCount();

	CheckBlock( flim, gBlock1 );
	CheckBlock( flim, gBlock2 );

	index = startBlock+1;
loop_start:
	for (;index!=FlimGetBlockCount( flim );index++)
	{
			//	Goal is to load the block 'index' from the disk into gReadBlock and start playing it
	
			//	We sync load the data
		dlog_str( "\nFlimReadBlock(index)\n" );
		exec_log();
		FlimReadBlock( flim, index, gReadBlock );
		CheckBlock( flim, gBlock1 );
		CheckBlock( flim, gBlock2 );

			//	We switch to the next one
		gReadBlock = GetOtherBlock( gReadBlock );
		exec_log();

		dlog_str( "\n MAIN LOOP WILL WAIT\n" );
		exec_log();

			//	We wait for that 'next one' to be available
		dlog_str( "\nBlockWaitPlayed(index-1)\n" );
		exec_log();
		theResult = BlockWaitPlayed( gReadBlock );
		if (theResult!=kDone)
		{
			goto end;	//	User abort
		}

		dlog_str( "\n MAIN WILL READ\n" );
		exec_log();
	}

	if (loop)
	{
			//	Seamless loop: while VBL plays the last block, seek back and read block 0
		FlimSeekStart( flim );
		FlimReadBlock( flim, 0, gReadBlock );
		gReadBlock = GetOtherBlock( gReadBlock );
		theResult = BlockWaitPlayed( gReadBlock );
		if (theResult!=kDone)
			goto end;
		index = 1;
		goto loop_start;
	}

	dlog_str( "\n Wait for last block\n" );
	exec_log();

		//	Wait for last block
	gReadBlock->status = blockClosed;	//	So the interrupt passes the block to played
	theResult = BlockWaitPlayed( GetOtherBlock( gReadBlock ) );
	
end:

	dlog_str( "\n Wait for stop\n" );
	exec_log();

	gState = stopRequestedState;

		//	Wait for the VBL or Sound Interrupt to acknowledge the end
		//	(it may have stopped already, on the stop key)
	while (!PlaybackIsStopped())
		;

	dlog_str( "\n Stopped\n" );
	exec_log();


#ifdef VERBOSE
	printf( "Is VLB %s\n", PreferenceGetIsPlaybackVBL()?"YES":"NO" );
#endif

	gPlayback.dispos();

#ifndef MINI_PLAYER
	if (theResult==kSeek)
	{
		if (SeekScreen( flim, &startFrame, &startTick ))
			DrawMouse();
		else
		{
				//	Nowhere to go (forward, after the last seek point): go on.
				//	With single-tick frames, the screen shows what is before
				//	sFrame. Otherwise, the Sound Manager may have drawn sFrame
				//	already (it draws a frame on its first tick and moves to the
				//	next one after its last): go to the seek point before.
				//	At the end of the flim, all the frames are drawn: stay there
			startFrame = sFrame;
			startTick = sTick;
			if (!FlimGetIsSingleTick( flim ) && sFrame<sFrameCount)
			{
				sSeekTick = sTick;
				sSeekForward = FALSE;
				if (!SeekScreen( flim, &startFrame, &startTick ))
				{
					theResult = kError;
					goto done;
				}
				DrawMouse();
			}
		}
		goto play_from;
	}
#endif

#ifndef MINI_PLAYER
done:
#endif
	tick = TickCount()-tick;

	if (theResult==kCodecError)
		MessageStr( "\pThis flim is damaged, or needs a more recent MacFlim" );

#ifdef DISPLAY_STATS

	printf( "Stats:\n" );
	printf( "# of re-entries  (code was in callback when callback completed) : %ld\n", gReentryCount );
	printf( "# of stalled ticks (callback was not able to provide sound)     : %ld\n", gStalledTicks );
	printf( "# of played frames (sound was provided)                         : %ld\n", gPlayedFrames );
	printf( "# of elapsed ticks (measured from the outside)                  : %ld\n", tick );
	printf( "# of wait spings (busy loop count)                              : %ld\n", gSpinCount );
	printf( "\n  --- press mouse to exit MacFlim Player Demo ---\n" );

	while (Button())
		;
	while (!Button())
		;
#endif

	return theResult;
}

ePlayResult PlayFlim( FlimPtr flim, short playback_left, short playback_top, Boolean silent )
{
	return PlayFlimInternal( flim, playback_left, playback_top, silent, FALSE );
}

ePlayResult PlayFlimLoop( FlimPtr flim, short playback_left, short playback_top, Boolean silent )
{
	return PlayFlimInternal( flim, playback_left, playback_top, silent, TRUE );
}

ePlayResult PlayFlimFile( Str255 fName, short vRefNum, long dirID, eFileAPI api, Boolean silent )
{
		//	Open flim
	FlimPtr flim = FlimOpenByName( fName, vRefNum, dirID, api );
	ePlayResult theResult;
	struct FlimInfo *fi;
	short playback_x, playback_y;

	if (!flim)
		return kFileError;

	do
	{
		fi = FlimGetInfo( flim );
		playback_x = (gScreen->width - fi->width)/2;
		playback_y = (gScreen->height - fi->height)/2;

#ifdef SYNCPLAY
		theResult = FlimSyncPlay( flim, playback_x, playback_y );
		goto close;
#endif

		theResult = PlayFlim( flim, playback_x, playback_y, silent );
	}
	while (theResult==kRestart);

close:
	FlimDispos( flim );

	return theResult;
}

//	-------------------------------------------------------------------
//	Plays a file in a loop
//	-------------------------------------------------------------------

ePlayResult PlayFlimFileLoop( Str255 fName, short vRefNum, long dirID, eFileAPI api, Boolean silent )
{
	ePlayResult theResult;

	do
	{
		theResult = PlayFlimFile( fName, vRefNum, dirID, api, silent );
	} while (theResult==kDone);		//	Loop over if no button click

	return theResult;
}

void InitPlayback( void )
{
	gScreen = &gScreenRec;	//	XCMD
}

