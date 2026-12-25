#include <Memory.h>
#include <Sound.h>

#include "Flim.h"
#include "Util.h"

//	-------------------------------------------------------------------
//	Each frame is composed of a tick count followed by FrameDataRecords
//	First one is sound
//	Second is video
//	...then iterates back
//	-------------------------------------------------------------------

struct FrameDataRecord
{
	unsigned short data_size;		//	Size of the data, including header
	unsigned char  data[1];			//	Data
};

//	-------------------------------------------------------------------
//	Having a pointer to a frame data, moves to the next one
//	-------------------------------------------------------------------

typedef struct FrameDataRecord *FrameDataPtr;
FrameDataPtr NextDataPtrS( FrameDataPtr ptr );
FrameDataPtr NextDataPtrV( FrameDataPtr ptr );

//	-------------------------------------------------------------------
//	Block states
//	When in-memory, blocks go via different states in their lifecycle
//
//	unused -> reading -> ready -> playing -> played -> closed
//				^                              |
//				+------------------------------+
//
//	-------------------------------------------------------------------

enum
{
	blockUnused = 0,		//	Nothing to be done
	blockReading = 1,		//	A PBRead is active on the block
	blockReady = 2,			//	The block have data in read from the disk
	blockPlaying = 3,		//	Content of the block is currently used by the sound driver
	blockPlayed = 4,		//	The content of the block have been played
	blockClosed = 5			//	We don't use this block anymore
};

//	-----------------------------¬--------------------------------------
//	In-memory block record
//	-------------------------------------------------------------------

struct BlockRecord
{
	short status;			//	The status of this block
	long index;				//	Index in the file currently loaded in

	short ticks;			//	The current tick count
	FrameDataPtr sound;		//	The current sound
	FrameDataPtr video;		//	The current video

	short frames_left;		//	The number of frames left to play

	char buffer[1];			//	The data buffer we use
};

typedef struct BlockRecord *BlockPtr;


typedef enum
{
	kError,
	kDone,
	kAbort,
	kSkip,
	kPrevious,
	kRestart,
	kFileError,		//	File was not a FLIM
	kScreenError,	//	Cannot find a B&W screen to play
	kCodecError,	//	Don't know how to decode the flim
	kSeek			//	The user asked to move in the flim (never returned by PlayFlim)
}	ePlayResult;

extern BlockPtr gPlaybackBlock;

ePlayResult BlockWaitPlayed( BlockPtr blk );
BlockPtr GetOtherBlock( BlockPtr blk );
BlockPtr GetFirstBlock( void );

void CheckBlock( FlimPtr flim, BlockPtr blk );




//	Global state of player, set by the main loop
//	(the interrupt answers a stop request through PlaybackIsStopped())
enum State
{
	playingState = 0,
	stopRequestedState,
	pausedState			//	Set by init(), until the main loop starts the playback
};

extern short gState;

//	Statistics
extern long gSpinCount;		//	Main loop waits
extern long gPlayedFrames;	//	Frames played
extern long gReentryCount;	//	Interrupts that found the previous one still running
extern long gStalledTicks;	//	Interrupts with no frame ready (block not read yet)

//	-------------------------------------------------------------------
//	Shared by the playback methods
//	-------------------------------------------------------------------
//	A playback method is an interrupt routine (VBL task, sound
//	completion, or Sound Manager double-buffer callback). Each time it
//	is called, it does:
//
//		switch (PlaybackEnter( "NAME" ))
//		{
//			case kRunStop:		stop asking to be called again
//			case kRunSilence:	output silence (paused, waiting for the
//								main loop, or still busy)
//			case kRunPlay:
//				if (PlaybackGetFrame()==kFrameReady)
//				{
//					output PlaybackFrameSound() for gPlaybackBlock->ticks ticks
//					draw gPlaybackBlock->video
//					PlaybackNextFrame();
//				}
//				else output silence
//		}
//		PlaybackLeave();
//
//	Only the way sound is output and the way the routine gets called
//	again differ between methods.
//	-------------------------------------------------------------------

#define kTickSamples 370	//	Sound samples per tick (22254 Hz)

typedef enum
{
	kRunPlay,		//	Play the current frame
	kRunSilence,	//	Paused, waiting for the main loop, or the previous call is still running: output silence
	kRunStop		//	Playback is over: don't ask to be called again (later calls get kRunStop too)
}	eRun;

eRun PlaybackEnter( const char *name );
void PlaybackLeave( void );

//	-------------------------------------------------------------------
//	Playback controls
//	-------------------------------------------------------------------
//	The keys and the mouse button are read by PlaybackEnter(), at
//	interrupt time: the main loop can spend seconds in a disk read,
//	and would miss a short key press. The main loop reads them too
//	while it waits, as the interrupt can run rarely (Sound Driver
//	paths, when paused).
//
//	Stop and pause act at once. Skip, previous, restart and seek need
//	the disk: the playback freezes (silence) until the main loop acts on
//	PlaybackRequest().
//
//	Seek (flims with seek points only): Left/Right arrows (ADB) or
//	',' / '.' move 10 seconds back or forward (a minute with Shift),
//	digits 0 to 9 go to 0% to 90% of the flim.
//
//	Mini MacFlim and the XCMD only have stop.
//	-------------------------------------------------------------------

	//	Before a playback starts: no request, not paused
void PlaybackControlsReset( void );

	//	Reads the keys and the mouse button (PlaybackEnter() and
	//	BlockWaitPlayed() call it)
void PlaybackReadControls( void );

	//	What the user asked: kDone (nothing), kAbort, kSkip, kPrevious, kRestart or kSeek
ePlayResult PlaybackRequest( void );

	//	The interrupt has stopped (stop requested, or the stop key)
Boolean PlaybackIsStopped( void );

	//	For an interrupt routine that can't ask to be called again: ends the
	//	playback (no dialog and no ExitToShell at interrupt time)
void PlaybackFail( void );

typedef enum
{
	kFrameReady,	//	gPlaybackBlock has a frame to play
	kFrameStalled,	//	The next block isn't read yet: output silence and retry
	kFlimOver		//	Last block played: output silence until stopped
}	eFrame;

eFrame PlaybackGetFrame( void );

	//	The current frame's sound (a Sound Driver free-form record:
	//	kTickSamples samples per tick), or NULL if silent or muted
FFSynthPtr PlaybackFrameSound( void );

	//	The current frame has been played: move to the next one
void PlaybackNextFrame( void );

//	Initialize globals for playback
void InitPlayback( void );

//	#### playbackvbl (should not be visible)
//void InstallPlaybackHandler( void );
//void RemovePlaybackHandler( void );

ePlayResult PlayFlim( FlimPtr flim, short playback_left, short playback_top, Boolean silent );
ePlayResult PlayFlimLoop( FlimPtr flim, short playback_left, short playback_top, Boolean silent );
ePlayResult PlayFlimFile( Str255 fName, short vRefNum, long dirID, eFileAPI api, Boolean silent );
ePlayResult PlayFlimFileLoop( Str255 fName, short vRefNum, long dirID, eFileAPI api, Boolean silent );

//void FlimSoundStop( void );
//void FlimSoundStart( void );

ePlayResult FlimSyncPlay( FlimPtr flim, short playback_left, short playback_top );

BlockPtr FlimInitBlock( FlimPtr flim, Ptr block );
void FlimDispos( FlimPtr flim );
void FlimReadBlock( FlimPtr flim, long index, BlockPtr blk );

typedef void (*PlaybackControlFunc)( void );

struct Playback
{
	//	Install the interrupt functions and start playback in paused state
	PlaybackControlFunc init;

	//	Resumes playback in paused state
	PlaybackControlFunc resume;

	//	Clean up a stopped playback
	PlaybackControlFunc dispos;
};

void PlaybackVBLInit( struct Playback *playback );
void PlaybackSoundInit( struct Playback *playback );
void PlaybackVBLSoundInit( struct Playback *playback );
	//	Sound Manager double buffer, for Sound Manager 3 (which clicks with the Sound Driver)
Boolean PlaybackSoundManagerAvailable( void );
void PlaybackSoundManagerInit( struct Playback *playback );

extern struct Playback gPlayback;


