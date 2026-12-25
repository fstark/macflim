#ifndef FLIM_INCLUDED__
#define FLIM_INCLUDED__

#include "Util.h"

//	-------------------------------------------------------------------
//	THE FLIM OBJECT AND ASSOCIATED FUNCTION
//	-------------------------------------------------------------------

/*
	File format: (NOT UP TO DATE)
		File header: 'FLIM' + 0x0a + 1013 characters of comments +
		
		2 character of checksum.

		Checksum is the fletcher16 of bytes 1024 to the end of file.

		Video header starts at 0x400 (1024)

		2 bytes version
		4 bytes toc offset
		4 bytes frame count
		2 bytes rowBytes
		2 bytes lines
		1 byte  silence bool
		53 bytes of filler

		frame_count times:
			2 bytes : ticks
			2 bytes : sound_size
					  including 2 bytes sound_size and header,
					  eg: 378 if only a single tick of data)
			6 bytes : sound header
			n bytes : sound_size-8 bytes of sound data
					  8 bits unsigned mono 22200Hz
			          size multiple of 370
			2 bytes : video_size (big endian)
			          size of encoded video for this frame
			          including 2 bytes of video_size
			n bytes : video_size-2 bytes of video data

		toc for each entry:
			2 bytes : size of frame
*/

struct FlimRec;
typedef struct FlimRec* FlimPtr;

//	-------------------------------------------------------------------
//	Opens a flim by name
//	-------------------------------------------------------------------

FlimPtr FlimOpenByName( Str255 fName, short vRefNum, long dirID, eFileAPI api );
FlimPtr FlimOpenByNameAnyVolumes( Str255 fName, short vRefNum, long dirID, eFileAPI api );

//	-------------------------------------------------------------------
//	Return last flim error (only used for open)
//	-------------------------------------------------------------------

OSErr FlimError( void );

//	-------------------------------------------------------------------
//	Deallocate associated data structures. Will close the file.
//	-------------------------------------------------------------------

void FlimDispos( FlimPtr flim );

//	-------------------------------------------------------------------
//	Unclear if needs to be exposed: seek flim to start (for replay)
//	-------------------------------------------------------------------

void FlimSeekStart( FlimPtr flim );

//	-------------------------------------------------------------------
//	Number of blocks in that flim
//	-------------------------------------------------------------------

Size FlimGetBlockCount( FlimPtr flim );

//	-------------------------------------------------------------------
//	Max block size of the flim
//	-------------------------------------------------------------------

Size FlimGetMaxBlockSize( FlimPtr flim );

//	-------------------------------------------------------------------
//	Number of frames in that block (for sync playback)
//	-------------------------------------------------------------------

int FlimGetBlockFrameCount( FlimPtr flim, int index );

//	-------------------------------------------------------------------
//	Size of the block (for sync playback)
//	-------------------------------------------------------------------

Size FlimGetBlockSize( FlimPtr flim, int index );

//	-------------------------------------------------------------------
//	Get file ref num (for playback) -- #### TO BE REMOVED
//	-------------------------------------------------------------------

int FlimGetFileRefNum( FlimPtr flim );

//	-------------------------------------------------------------------
//	Returns TRUE if flim is silent
//	-------------------------------------------------------------------

Boolean FlimGetIsSilent( FlimPtr flim );

//	-------------------------------------------------------------------
//	Returns TRUE if flim has single-tick (ungrouped) frames
//	-------------------------------------------------------------------

Boolean FlimGetIsSingleTick( FlimPtr flim );

//	-------------------------------------------------------------------
//	Allocate and creates a new poster for the flim
//	-------------------------------------------------------------------

PicHandle FlimCreatePoster( FlimPtr flim );

//	-------------------------------------------------------------------
//	Returns the (shared) poster for the flim
//	-------------------------------------------------------------------

PicHandle FlimGetPoster( FlimPtr flim );

//	-------------------------------------------------------------------
//	Returns the flim name
//	-------------------------------------------------------------------

const char *FlimGetName( FlimPtr flim );

struct FlimInfo
{
	short width;	//	yet unused in playback
	short height;	//	unused in playback
	Boolean dummy;	//	unused, set to 0, reserved for future use
	Boolean silent;
	Size frameCount;
	Size ticks;
	short byterate;
	unsigned long codecs;	//	Bitmap of used codecs
};

struct FlimInfo *FlimGetInfo( FlimPtr flim );

//	-------------------------------------------------------------------
//	The initial framebuffer stream starts with a 2-byte type:
//	bits 0-14 are the pixel format, bit 15 tells that the flim ends
//	on this image (loop point), so it can loop without clearing.
//	-------------------------------------------------------------------

#define kFlimInitialFormatMask	0x7FFF
#define kFlimInitialFormatRaw	0x0000	//	1-bit packed rows (rowBytes = width/8)
#define kFlimInitialLoopPoint	0x8000

//	-------------------------------------------------------------------
//	Returns TRUE if flim contains an initial framebuffer stream.
//	O(1) metadata check only: no I/O and no allocation.
//	-------------------------------------------------------------------

Boolean FlimHasInitialFrame( FlimPtr flim );

//	-------------------------------------------------------------------
//	Returns TRUE if the flim ends on its initial frame, in a format
//	this player can display: it can then loop seamlessly.
//	O(1): the type is read when the flim is opened.
//	-------------------------------------------------------------------

Boolean FlimIsLoopPoint( FlimPtr flim );

//	-------------------------------------------------------------------
//	Reads optional initial framebuffer stream.
//	Returns TRUE and allocates *pixels on success (caller must MyDisposPtr).
//	Pixels are 1-bit packed rows (rowBytes = width/8).
//	-------------------------------------------------------------------

Boolean FlimReadInitialFrame( FlimPtr flim, short *width, short *height, Ptr *pixels, Size *pixelSize );

//	-------------------------------------------------------------------
//	SEEK POINTS (#80, see seek.hpp in flimmaker for the format)
//	-------------------------------------------------------------------
//	A seek point at frame K holds the part of the screen at frame K
//	that the frames up to the next seek point never write. To start
//	playing at a seek point, draw the seek point before it, then
//	replay the frames in between, without sound. The start of the
//	flim (initial frame or black) is a seek point at frame 0.
//	Nothing is read when the flim plays without seeking.
//	-------------------------------------------------------------------

	//	TRUE if the flim has seek points (O(1), no I/O)
Boolean FlimHasSeekPoints( FlimPtr flim );

struct FlimSeek
{
	long fromFrame;		//	First frame to replay, after drawing the seek point
	long toFrame;		//	Frame to start playing at (fromFrame to toFrame-1 are replayed)
	long toTick;		//	Tick of toFrame
	Size dataSize;		//	Size of the seek point to draw, unpacked at the start of the buffer
						//	(video data for ScreenUncompressFrame). 0: draw the start of the flim
};

	//	Finds where to start playing for targetTick: the first seek point at or
	//	after it if forward, else the last one at or before it (or the start of
	//	the flim), and unpacks the seek point to draw in buffer.
	//	Returns FALSE if there is none, or if buffer is too small.
Boolean FlimSeekFind( FlimPtr flim, long targetTick, Boolean forward, Ptr buffer, Size bufferSize, struct FlimSeek *seek );

	//	Index of the block that holds frame, and number of frames before it
	//	in that block (*skip). Places the file at the start of that block, for
	//	FlimReadBlock
int FlimSeekFrame( FlimPtr flim, long frame, short *skip );




/* #### IN PROGRESS

//	New flim management

//	Opens the specificed flim
OSErr FlimOpenByName( Str255 fName, short vRefNum, long dirID, eFileAPI api, short *fRefNum );

//	Looks for flim in a different volume (same name, same directory, potentially different volume)
Boolean FlimAdjustVolume( Str255 fName, short *vRefNum, long dirID, eFileAPI api );

//	Looks for flim in specific directory or below [PBHGetVol at startup!]
Boolean FlimFindInDirectory( Str255 fName, short vRefNum, long *dirID );

//	Looks for flim in specific directory or below [PBHGetVol at startup!]
Boolean FlimFindInVolume( Str255 fName, short vRefNum, long *dirID );
*/

#endif
