#include "Flim.h"

//	-------------------------------------------------------------------
//	INCLUDES
//	-------------------------------------------------------------------

#include "Util.h"
#include "Log.h"
#include "Config.h"
#include "Machine.h"
#include "Buffer.h"
#include <stdio.h>
#include "Resources.h"
#include "Preferences.h"

//	-------------------------------------------------------------------
//	FLIM FILE PARSING FUNCTIONS
//	-------------------------------------------------------------------
//	All routines for parsing the flim files
//	and provide "Block" information for playback
//	-------------------------------------------------------------------
//	For good playback, flims are read in blocks. Each of such block
//	contains a certain number of frames. The size of each block depends
//	on the flim and on playback parameters.
//	Block sizes are pre-computed in the flim structure in AccessItems
//	-------------------------------------------------------------------

//	-------------------------------------------------------------------
//	Structure that describes each of the blocks for accessing the flim
//	-------------------------------------------------------------------

struct AccessItem
{
	short frameCount;	//	Number of frames in this block
	Size blockSize;		//	Exact size of the block in bytes
};

//	-------------------------------------------------------------------
//	An opened flim
//	-------------------------------------------------------------------

typedef enum
{
	kFlimStreamInfo = 0,
	kFlimStreamFlim = 1,
	kFlimStreamToc = 2,
	kFlimStreamPoster = 3,
	kFlimStreamInitial = 4,
	kFlimStreamSeek = 5,

	kFlimStreamCount,		//	Number of types we know
	
	kFlimStreamDummy = 256	//	To make sure the compiler uses a short to store the enum
}	eFlimStreamType;

//	Stream #0 : Info
//	contains a FlimInfo

struct FlimStream
{
	eFlimStreamType type;
	Size offset;
	Size size;
};

struct FlimRec
{
	short fRefNum;
	Size blockSize;

	unsigned short fletcher16;	//	offset : 1022
	short version;		//	offset : 1024
	short streamCount;	//	offset : 1026

	struct FlimStream streams[kFlimStreamCount];	//	By type. Size 0: not in the flim
	
	Size streamOffset;	//	The offset to the end of streams table
	
	struct FlimInfo info;

	unsigned short initialType;	//	Type of the initial frame stream, if any

	long blockCount;
	struct AccessItem *accessTable;
	
	PicHandle poster;
	
	Str32 name;
};

//	-------------------------------------------------------------------

static Size FlimStreamGetOffset( FlimPtr flim, int index )
{
	struct FlimStream *s = flim->streams+index;
	return s->offset+flim->streamOffset;
}

//	-------------------------------------------------------------------

void FlimSeekStart( FlimPtr flim )
{
	OSErr err = SetFPos( flim->fRefNum, fsFromStart, FlimStreamGetOffset( flim, kFlimStreamFlim ) );
	assert( err==noErr, "FlimSeek" );
}

//	-------------------------------------------------------------------

	//	Reads at most maxSize bytes of the stream, returns how many

static Size FlimReadStream( FlimPtr flim, void *dest, int index, Size maxSize )
{
	struct FlimStream *s = flim->streams+index;
	Size size = s->size<maxSize ? s->size : maxSize;
	Size readSize = size;

	SetFPos( flim->fRefNum, fsFromStart, FlimStreamGetOffset( flim, index ) );
	FSRead( flim->fRefNum, &readSize, dest );
	if (readSize!=size)
		Abort( "\pBad flim stream" );

	return readSize;
}

//	-------------------------------------------------------------------

static Ptr FlimReadStreamNewPtr( FlimPtr flim, int index )
{
	Size s = flim->streams[index].size;
	Ptr p = MyNewPtr( s );
	assert( p!=NULL, "Not Enough Memory or bad file" );
	FlimReadStream( flim, p, index, s );
	return p;
}

//	-------------------------------------------------------------------

	//	TRUE if a frame must go to a new block: the current one is full
#define NEEDS_NEW_BLOCK( frames, currentSize, frameSize, blockSize ) \
	((frames)!=0 && ((currentSize)+(frameSize)>=(blockSize) || (frames)==32767))

static Size CountAccessEntries( unsigned short *toc, long frameCount, Size blockSize )
{
	Size blockCount = 1;
	Size currentSize = 0;
	long frames = 0;
	long index;
	
	for (index = 0; index != frameCount; index++)
	{
		if (NEEDS_NEW_BLOCK( frames, currentSize, toc[index], blockSize ))
		{
			blockCount++;
			currentSize = 0;
			frames = 0;
		}
		currentSize += toc[index];
		frames++;
	}
	
	return blockCount;
}

//	-------------------------------------------------------------------

	//	Tells why the flim can't be opened, and closes it. Returns NULL

static FlimPtr FlimOpenFailed( FlimPtr flim, Str255 message )
{
#ifdef MINI_PLAYER
	MessageStr( message );		//	It doesn't have the resources of our dialogs
#else
	ParamText( "\pError", message, "", "" );
	UtilModalDialog( kDLOGErrorNonFatal );
#endif
	FlimDispos( flim );
	return NULL;
}

//	-------------------------------------------------------------------
//	Checks all that playback relies on: at interrupt time, it is too
//	late to find out that the file is damaged
//	-------------------------------------------------------------------

static FlimPtr FlimOpen( short fRefNum, Size maxBlockSize )
{
	Size read_size;
	Size file_size = 0;
	Size movie_size = 0;	//	According to the table of contents
	FlimPtr flim = (FlimPtr)NewPtrNoFail( sizeof( struct FlimRec ) );
	int i;

	flim->fRefNum = fRefNum;
	flim->blockSize = maxBlockSize;
	flim->name[0] = 0;

	flim->accessTable = NULL;
	flim->poster = NULL;


/*	flim->fletcher16 = -1;
	flim->version = -1;
	flim->streamCount = -1;
	flim->streamOffset = -1;
	flim->blockCount = -1;
	flim->accessTable = NULL;
	flim->poster = NULL;
*/

	if (maxBlockSize<=0)
	{
		return FlimOpenFailed( flim, "\pBuffer size are too small to play flims. Please correct in preferences." );
	}

		//	Read fletcher, version and stream count
	SetFPos( flim->fRefNum, fsFromStart, 1022 );
	read_size = 6;
	FSRead( fRefNum, &read_size, &flim->fletcher16 );
	if (read_size==0)
	{	//	Empty file, exit
		FlimDispos( flim );
		return NULL;
	}

		//	Check version
	if (read_size!=6 || flim->version!=1)
	{
		return FlimOpenFailed( flim, "\pFile corrupted or wrong version (expected version 1)" );
	}

		//	This is how the stream offsets points to
	flim->streamOffset = 1024 + 2 + 2 + flim->streamCount*(long)sizeof( struct FlimStream );
	GetEOF( fRefNum, &file_size );

		//	Read streams, and place them by type. We ignore the types we
		//	don't know. An empty stream is the same as no stream, and so is
		//	one that isn't completely in the file
	for (i=0;i!=kFlimStreamCount;i++)
		flim->streams[i].size = 0;

	for (i=0;i<flim->streamCount;i++)
	{
		struct FlimStream stream;
		short type;
		Size available = file_size-flim->streamOffset;

		read_size = sizeof( stream );
		if (FSRead( fRefNum, &read_size, &stream )!=noErr)
			break;		//	Truncated: a stream we need will be missing

		if (stream.offset<0 || stream.offset>available
			|| stream.size<0 || stream.size>available-stream.offset)
			continue;

		type = stream.type;
		if (type>=0 && type<kFlimStreamCount && flim->streams[type].size==0)
			flim->streams[type] = stream;
	}

		//	The others are optional
	if (flim->streams[kFlimStreamInfo].size<16
		|| flim->streams[kFlimStreamFlim].size==0
		|| flim->streams[kFlimStreamToc].size==0)
	{
		return FlimOpenFailed( flim, "\pFile is incomplete (no info, movie or table of contents)" );
	}

		//	Read info
	{
		Size res = FlimReadStream( flim, &flim->info, kFlimStreamInfo, sizeof( flim->info ) );

			//	Old flims don't have the codec list, so we force it to "all reasonable"
		if (res<sizeof( flim->info ))
		{	//	1c = 11100 => Copy + Invert + Z32, no Z16, no NULL
			flim->info.codecs = 0x0000001CL;
		}
	}

		//	The table of contents has 2 bytes per frame
	if (flim->info.width<=0 || flim->info.height<=0
		|| flim->info.frameCount<=0
		|| flim->info.frameCount>flim->streams[kFlimStreamToc].size/2)
		return FlimOpenFailed( flim, "\pFile is corrupted (wrong size or number of frames)" );

	{
		unsigned short *toc;	//	Size of each frame
		Size index;
		Size currentSize;
		long frameCount;
		Size blockIndex = 0;

		toc = (unsigned short *)FlimReadStreamNewPtr( flim, kFlimStreamToc );

#ifndef MINI_PLAYER // Miniplayer don't support network play for now
		if (PreferencesGetSingleFrameReadAhead())
		{	//	We build an access table with a single frame
			long l = flim->info.frameCount;
			struct AccessItem *p = (struct AccessItem *)MyNewPtr( sizeof(struct AccessItem)*l );
			unsigned short *q = toc;

			if (!p)
			{
				MyDisposPtr( (Ptr)toc );
				return FlimOpenFailed( flim, "\pNot enough memory to load this flim in network mode." );
			}
			
			flim->accessTable = p;
			flim->blockCount = l;

				//	Blocks size are a single frame
			while (l--)
			{
				p->frameCount = 1;
				p->blockSize = *q++;
				movie_size += p->blockSize;
				p++;
			}
		}
		else
#endif
		{
			Size maxAccessEntries = CountAccessEntries( toc, flim->info.frameCount, flim->blockSize );
			flim->accessTable = (struct AccessItem *)NewPtrNoFail( sizeof(struct AccessItem)*maxAccessEntries );
	
			frameCount = 0;
			currentSize = 0;
			flim->blockCount = 0;
			for (index=0;index!=flim->info.frameCount;index++)
			{
			
				//	If we need to go to the next block, so be it
				if (NEEDS_NEW_BLOCK( frameCount, currentSize, toc[index], flim->blockSize ))
				{
					frameCount = 0;
					currentSize = 0;
					blockIndex++;
				}
	
				frameCount++;
				flim->accessTable[blockIndex].frameCount = frameCount;
				currentSize += toc[index];
				movie_size += toc[index];
				if (currentSize>flim->blockSize)
				{
					MyDisposPtr( (Ptr)toc );
					return FlimOpenFailed( flim, "\pBuffer size is too small to load this flim. Please change buffer size in Preferences." );
				}
				flim->accessTable[blockIndex].blockSize = currentSize;
			}
			
			flim->blockCount = maxAccessEntries;
		}
		MyDisposPtr( (Ptr)toc );
	}

	if (movie_size>flim->streams[kFlimStreamFlim].size)
		return FlimOpenFailed( flim, "\pFile is corrupted (wrong table of contents)" );

		//	Read the type of the initial frame, if any (see kFlimInitialLoopPoint)
	flim->initialType = kFlimInitialFormatRaw;
	if (FlimHasInitialFrame( flim ))
	{
		read_size = 2;
		SetFPos( flim->fRefNum, fsFromStart, FlimStreamGetOffset( flim, kFlimStreamInitial ) );
		FSRead( flim->fRefNum, &read_size, &flim->initialType );
		if (read_size!=2)
			flim->initialType = kFlimInitialFormatRaw;
	}

	flim->poster = NULL;

	FlimSeekStart( flim );

	return flim;
}

//	-------------------------------------------------------------------

static sTotalOpen = 0;
static sFlimError = noErr;

OSErr FlimError( void )
{
	return sFlimError;
}

FlimPtr FlimOpenByName( Str255 fName, short vRefNum, long dirID, eFileAPI api )
{
	Size maxBlockSize = BufferGetSize()-64;	//	16 is enough (sizeof BlockRecord)

		//	Open flim (MFS/HFS fashion)
	OSErr err;
	short fRefNum;

	FlimPtr flim = NULL;

	if (api==kMFS)
	{		//	MFS
		ParamBlockRec pb;

		//printf( "FlimOpenByName %d %s\n", vRefNum, fName );

		pb.ioParam.ioCompletion = NULL;
		pb.ioParam.ioNamePtr = fName;
		pb.ioParam.ioVRefNum = vRefNum;
		pb.ioParam.ioVersNum = 0;
		pb.ioParam.ioPermssn = fsRdPerm;
		pb.ioParam.ioMisc = NULL;
		err = PBOpen( &pb, FALSE );
		fRefNum = pb.ioParam.ioRefNum;
	}
	else
	{		//	HFS
		HParamBlockRec pb;

		//printf( "FlimOpenByName %d %s\n", vRefNum, fName );

		pb.ioParam.ioCompletion = NULL;
		pb.ioParam.ioNamePtr = fName;
		pb.ioParam.ioVRefNum = vRefNum;
//		pb.ioParam.ioVersNum = 0;
		pb.ioParam.ioPermssn = fsRdPerm;
		pb.ioParam.ioMisc = NULL;
		pb.fileParam.ioDirID = dirID;
		err = PBHOpen( &pb, FALSE );

		fRefNum = pb.ioParam.ioRefNum;
	}

#ifdef VERBOSE
	printf( "%#s in %d\n", fName, vRefNum );
#endif

	if (err!=noErr)
	{
		sFlimError = err;
		return NULL;
	}
	
	sTotalOpen++;

//	printf( "OPEN:  TOTAL OPEN FLIM:%d\n", sTotalOpen );

	flim = FlimOpen( fRefNum, maxBlockSize );
	
	if (!flim)
	{
		return NULL;
	}

#ifndef MINI_PLAYER
	StrCpyPP( flim->name, fName );
#else
	flim->name[0] = 0;
#endif

	return flim;
}

//	-------------------------------------------------------------------

void FlimDispos( FlimPtr flim )
{
	Size growBytes;
	
	sTotalOpen--;

//	printf( "CLOSE: TOTAL OPEN FLIM:%d\n", sTotalOpen );
	
	if (flim->accessTable) MyDisposPtr( (Ptr)(flim->accessTable) );
	if (flim->poster) DisposHandle( flim->poster );
	FSClose( flim->fRefNum );

	MyDisposPtr( (Ptr)flim );
	MaxMem( &growBytes );
}

//	-------------------------------------------------------------------

Size FlimGetBlockCount( FlimPtr flim )
{
	return flim->blockCount;
}

//	-------------------------------------------------------------------

int FlimGetBlockFrameCount( FlimPtr flim, long index )
{
	return flim->accessTable[index].frameCount;
}

//	-------------------------------------------------------------------

Size FlimGetBlockSize( FlimPtr flim, long index )
{
	return flim->accessTable[index].blockSize;
}

//	-------------------------------------------------------------------

int FlimGetFileRefNum( FlimPtr flim )
{
	return flim->fRefNum;
}

//	-------------------------------------------------------------------

Boolean FlimGetIsSilent( FlimPtr flim )
{
	return flim->info.silent;
}

//	-------------------------------------------------------------------

Boolean FlimGetIsSingleTick( FlimPtr flim )
{
	return flim->info.frameCount == flim->info.ticks;
}

//	-------------------------------------------------------------------

struct FlimInfo *FlimGetInfo( FlimPtr flim )
{
	return &flim->info;
}

Boolean FlimHasInitialFrame( FlimPtr flim )
{
	return flim->streams[kFlimStreamInitial].size >= 6;
}

Boolean FlimIsLoopPoint( FlimPtr flim )
{
	if (!FlimHasInitialFrame( flim ))
		return FALSE;

	if ((flim->initialType & kFlimInitialFormatMask) != kFlimInitialFormatRaw)
		return FALSE;

	return (flim->initialType & kFlimInitialLoopPoint) != 0;
}

Boolean FlimReadInitialFrame( FlimPtr flim, short *width, short *height, Ptr *pixels, Size *pixelSize )
{
	unsigned char *stream;
	Size streamSize;
	Size payloadSize;
	unsigned char *p;

	if (width)
		*width = 0;
	if (height)
		*height = 0;
	if (pixels)
		*pixels = NULL;
	if (pixelSize)
		*pixelSize = 0;

	if (!FlimHasInitialFrame( flim ))
		return FALSE;

		//	Only raw bitmaps are supported
	if ((flim->initialType & kFlimInitialFormatMask) != kFlimInitialFormatRaw)
		return FALSE;

	stream = (unsigned char *)FlimReadStreamNewPtr( flim, kFlimStreamInitial );
	if (!stream)
		return FALSE;

	streamSize = flim->streams[kFlimStreamInitial].size;

	p = stream;
	/* type, already read in initialType */
	p += 2;

	if (width)
		*width = (short)(p[0] * 256 + p[1]);
	p += 2;

	if (height)
		*height = (short)(p[0] * 256 + p[1]);

	payloadSize = streamSize - 6;

	if (pixelSize)
		*pixelSize = payloadSize;

	if (pixels)
	{		//	In place: Mini MacFlim doesn't have the memory for a second copy
		BlockMove( stream+6, stream, payloadSize );
		*pixels = (Ptr)stream;
	}
	else
		MyDisposPtr( stream );

	return TRUE;
}

//	-------------------------------------------------------------------
//	SEEK POINTS
//	-------------------------------------------------------------------

long FlimSeekFrame( FlimPtr flim, long frame, short *skip )
{
	long index = 0;
	Size offset = 0;
	OSErr err;

	while (index<flim->blockCount-1 && frame>=flim->accessTable[index].frameCount)
	{
		frame -= flim->accessTable[index].frameCount;
		offset += flim->accessTable[index].blockSize;
		index++;
	}

	err = SetFPos( flim->fRefNum, fsFromStart, FlimStreamGetOffset( flim, kFlimStreamFlim )+offset );
	assert( err==noErr, "FlimSeekFrame" );

	*skip = frame;
	return index;
}

#ifndef MINI_PLAYER

Boolean FlimHasSeekPoints( FlimPtr flim )
{
	return flim->streams[kFlimStreamSeek].size >= 8;
}

struct SeekHeader
{
	short format;		//	0: z32 video data packed with PackBits
	short reserved;
	long count;
};

struct SeekEntry
{
	long frame;
	long tick;
	long packedSize;
	long unpackedSize;
};

#define kSeekEntriesPerRead 32

//	PackBits, as the toolbox's (which may only do 127 bytes at a time)
static void SeekUnpack( unsigned char *src, Size srcSize, unsigned char *dst, Size dstSize )
{
	unsigned char *end = dst+dstSize;
	short n;

	while (dst<end && srcSize>0)
	{
		n = *(signed char *)src++;
		srcSize--;
		if (n>=0)
		{
			n++;
			srcSize -= n;
			while (n-- && dst<end)
				*dst++ = *src++;
		}
		else if (n!=-128)
		{
			n = 1-n;
			srcSize--;
			while (n-- && dst<end)
				*dst++ = *src;
			src++;
		}
	}
}

Boolean FlimSeekFind( FlimPtr flim, long targetTick, Boolean forward, Ptr buffer, Size bufferSize, struct FlimSeek *seek )
{
	struct SeekHeader header;
	struct SeekEntry entries[kSeekEntriesPerRead];
	struct SeekEntry landing;		//	Where we start playing
	struct SeekEntry drawn;			//	The seek point before it, to draw
	struct SeekEntry previous;		//	The one before the entry being looked at
	long drawnOffset = 0;			//	Offset of the data of drawn
	long previousOffset = 0;
	long dataOffset = 0;			//	Offset of the data of the entry being looked at
	Boolean found = FALSE;
	Boolean done = FALSE;
	Size streamStart;
	Size readSize;
	long base;
	short n;
	short i;
	OSErr err;

	if (!FlimHasSeekPoints( flim ))
		return FALSE;

	streamStart = FlimStreamGetOffset( flim, kFlimStreamSeek );
	err = SetFPos( flim->fRefNum, fsFromStart, streamStart );
	readSize = sizeof( header );
	if (!err)
		err = FSRead( flim->fRefNum, &readSize, &header );
	if (err || readSize!=sizeof( header ) || header.format!=0)
		return FALSE;

		//	The start of the flim is a seek point at frame 0, with no data
	previous.frame = previous.tick = previous.packedSize = previous.unpackedSize = 0;

		//	Entries are sorted: read them in chunks until we know
	for (base=0;base<header.count && !done;base+=n)
	{
		n = header.count-base>kSeekEntriesPerRead ? kSeekEntriesPerRead : header.count-base;
		readSize = n*(long)sizeof( struct SeekEntry );
		err = FSRead( flim->fRefNum, &readSize, entries );
		if (err || readSize!=n*(long)sizeof( struct SeekEntry ))
			return FALSE;

		for (i=0;i!=n && !done;i++)
		{
			struct SeekEntry *e = entries+i;

			if (forward ? e->tick>=targetTick : e->tick<=targetTick)
			{
				landing = *e;
				drawn = previous;
				drawnOffset = previousOffset;
				found = TRUE;
				if (forward)
					done = TRUE;
			}
			else if (!forward)
				done = TRUE;

			previous = *e;
			previousOffset = dataOffset;
			dataOffset += e->packedSize;
		}
	}

	if (!found)
	{
		if (forward)
			return FALSE;	//	Nothing after the target

			//	Before the first seek point: the start of the flim
		seek->fromFrame = seek->toFrame = seek->toTick = 0;
		seek->dataSize = 0;
		return TRUE;
	}

	seek->fromFrame = drawn.frame;
	seek->toFrame = landing.frame;
	seek->toTick = landing.tick;
	seek->dataSize = drawn.unpackedSize;

	if (drawn.unpackedSize==0)
		return TRUE;	//	The start of the flim

		//	Read the packed data at the end of the buffer, and unpack it at its start
	if (drawn.packedSize+drawn.unpackedSize>bufferSize)
		return FALSE;

	err = SetFPos( flim->fRefNum, fsFromStart,
		streamStart+sizeof( header )+header.count*sizeof( struct SeekEntry )+drawnOffset );
	readSize = drawn.packedSize;
	if (!err)
		err = FSRead( flim->fRefNum, &readSize, buffer+bufferSize-drawn.packedSize );
	if (err || readSize!=drawn.packedSize)
		return FALSE;

	SeekUnpack( (unsigned char *)buffer+bufferSize-drawn.packedSize, drawn.packedSize,
		(unsigned char *)buffer, drawn.unpackedSize );

	return TRUE;
}

//	-------------------------------------------------------------------

#define kPosterSize	(128/8*86L)

PicHandle FlimCreatePoster( FlimPtr flim )
{
	Ptr poster;
	BitMap posterBits;
	RgnHandle saveClip;
	PicHandle posterHandle;
	Size i;

	if (flim->streams[kFlimStreamPoster].size>=kPosterSize)
		poster = FlimReadStreamNewPtr( flim, kFlimStreamPoster );
	else
	{		//	No poster: white
		poster = NewPtrNoFail( kPosterSize );
		for (i=0;i!=kPosterSize;i++)
			poster[i] = 0;
	}

	posterBits.baseAddr = poster;
	posterBits.rowBytes = 128/8;
	SetRect( &posterBits.bounds, 0, 0, 128, 86 );

//	posterBits.rowBytes = 86/8;
//	SetRect( &posterBits.bounds, 0, 0, 86, 128 );

	saveClip = NewRgn();
	GetClip( saveClip ); 
	ClipRect( &posterBits.bounds );
	posterHandle = OpenPicture( &posterBits.bounds );
	CopyBits( &posterBits, &thePort->portBits, &posterBits.bounds, &posterBits.bounds, srcCopy, 0L );	
	ClosePicture();
	SetClip( saveClip );
	DisposeRgn( saveClip );

	MyDisposPtr( poster );
	
	return posterHandle;
}

//	-------------------------------------------------------------------

PicHandle FlimGetPoster( FlimPtr flim )
{
	if (!flim->poster)
		flim->poster = FlimCreatePoster( flim );	
	return flim->poster;
}

//	-------------------------------------------------------------------

const char *FlimGetName( FlimPtr flim )
{
	return (const char *)flim->name;
}

//	-------------------------------------------------------------------

FlimPtr FlimOpenByNameAnyVolumes( Str255 fName, short vRefNum, long dirID, eFileAPI api )
{
	FlimPtr flim = NULL;
	
	flim = FlimOpenByName( fName, vRefNum, dirID, api );

	if (!flim)
	{
		QElemPtr drives;
		
		for (drives = GetDrvQHdr()->qHead;drives;drives=drives->qLink)
		{
			OSErr err;
			Str255 volName;
			short newVRefNum;
			long freeBytes;

			err = GetVInfo( ((DrvQEl*)drives)->dQDrive, volName, &newVRefNum, &freeBytes );

			if (!err && vRefNum!=newVRefNum)	//	Ignoring errors seems the most logical play
			{
				flim = FlimOpenByName( fName, newVRefNum, dirID, api );
				if (flim)
					break;
			}
		}
	}
	return flim;
}

#else

const char *FlimGetName( FlimPtr flim ) { return ""; }

#endif

