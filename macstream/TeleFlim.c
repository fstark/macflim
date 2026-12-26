/*
	TeleFlim: plays the flim that flimstreamer sends.

	It says hello to the server, then keeps half a second of packets in
	reserve. An interrupt counts the ticks and plays the sound, 60 times per
	second: from the screen on a Plus or a SE, from the sound driver on others,
	or from the Sound Manager if it is recent. The main loop receives, and draws
	the packets of the tick.
	We are the clock: we tell the server which tick we
	play and which packets we got, and it stays ahead of us.

	See docs/STREAMING-SOUND.md, and src/streaming/client_reserve.cpp for the
	same thing with its tests.

	Click to stop.
*/

#pragma options(!mc68020)			/* to run on a Plus too */

#include <Retrace.h>
#include <Sound.h>

#include "MacUDP.h"
#include "ServerAddress.h"
#include "Codec.c"					/* MacFlim's own decoders */

#define kPort 5004

#define kPacketSize 1472			/* the largest one */
#define kByterate 2000				/* sound and video, per tick, on average. A Mac II can do 2500, but a real network card costs more */
#define kPlusByterate 1200			/* a Plus can't receive much more, with the sound to play */
#define kSamples 370				/* of sound per tick */
#define kSoundHeader 6				/* for the sound driver, before them */
#define kSoundTick (kSoundHeader + kSamples)
#define kMaxSoundTicks 3			/* the sound of a packet is for its tick and the next ones, this many in all */
#define kSlots 128					/* packets that we can keep. A power of 2 */
#define kDelay 30					/* ticks in reserve before we start */
#define kBuffer 65536L				/* for the packets MacTCP received */
#define kReads 8					/* reads waiting at the same time */
#define kSends 4					/* the first one can take 2 seconds to end */
#define kHistory 256				/* packets described in each feedback */

#define kHelloEvery 60				/* ticks */
#define kFeedbackEvery 6
#define kQuiet 60					/* ticks without a packet: play what we have */
#define kLastImage 120				/* the last image stays for that long */
#define kSilence 600				/* the server is gone */

#define kMagicHello 'FLMS'
#define kMagicAck 'FLMA'
#define kMagicData 'FLMD'
#define kMagicFeedback 'FLMR'

	/* The packets */

typedef struct
{
	long magic;
	short version, width, height, byterate;
	char dither, codecCount;
	char codecs[8];
	short delay;
	unsigned short session;
} Hello;

#define kVersion 3

typedef struct
{
	long magic;
	unsigned short session;
	unsigned char soundTicks;		/* ticks of sound, 0 to 3 */
	unsigned char soundLead;		/* the first one is for tick + soundLead */
	unsigned long seq, tick;
	char data[2];					/* sound (kSoundTick for each tick), then video. Without any, it is the end */
} Packet;
#define kPacketHeader 16

typedef struct
{
	long magic;
	unsigned short session, room;
	unsigned long tick, last;
	unsigned char history[kHistory/8];
} Feedback;

	/* QuickDraw's globals. thePort is the last one, screenBits is lower */
static char quickdraw[206];
#define kThePort 202
#define kScreenBits 80
#define kArrow 94

#define MBarHeight (*(short *)0xBAA)
#define GrayRgn (*(RgnHandle *)0x9EE)

static WindowPtr window;
static short menuBar;
static RgnHandle desktop;			/* before we took the whole screen */
static BitMap screen;

static struct CodecControlBlock ccb;
static DisplayProc procs[kCodecCount];

	/* MacTCP ends some calls only at the next VBL, so several reads wait at once */
static UDPParam reads[kReads], returns[kReads], callPB, sends[kSends];
static Ptr stream;
static short driver;

	/* The reserve. A packet waits in the slot given by its number */
typedef struct { Packet *p; short size; short state; } Slot;
#define kEmpty 0
#define kWaiting 1					/* to be drawn */
#define kDrawn 2					/* its sound isn't over */
static Slot slots[kSlots];
static unsigned short session;
static long delay;
static unsigned long got[256];		/* numbers of the packets received, by their low byte */

	/* Changed by the interrupt */
static volatile unsigned long tick;		/* being played, from 1 */
static volatile Boolean playing;
static volatile long quiet;				/* ticks since the last packet */
static long pauses, badVideo, lateImages;

	/* Changed by the main loop, with interrupts off */
static volatile unsigned long lastSeq, lastTick;	/* the latest that we have */
static volatile unsigned long nextSeq = 1;	/* everything before is over, or lost */
static volatile unsigned long drawSeq = 1;	/* everything before was drawn, or is lost */
static volatile Boolean endKnown;
static Boolean ended;

	/* The VBL task finds our globals with the A5 in front of it */
static struct { long myA5; VBLTask vbl; } task;

	/* What happened */
static long received, late, refused, bytes, startTicks, stopTicks;
static long idle, baseIdle;			/* turns of the main loop with nothing to do, and in a free second */

	/* Codec.c needs these */
Ptr MyNewPtr( Size size ) { return NewPtr( size ); }
void MyDisposPtr( void *p ) { DisposPtr( p ); }

/* ------------------------------------------------------------ MacTCP */

static void UDPCallAsync( UDPParam *pb )
{
	asm { movea.l pb, a0
	      dc.w 0xA404 }
}

static void UDPPrepare( UDPParam *pb, short code )
{
	short i;
	char *p = (char *)pb;
	for (i = 0; i < sizeof(*pb); i++) p[i] = 0;
	pb->ioCRefNum = driver;
	pb->csCode = code;
	pb->stream = stream;
}

static char typed;					/* the key that stopped ShareTime, or 0 */

	/* Lets the other programs run. FALSE for a click or a key */
static Boolean ShareTime()
{
	EventRecord event;
	typed = 0;
	if (WaitNextEvent( everyEvent, &event, 1, 0L ))
	{
		if (event.what == keyDown && !(event.modifiers & cmdKey)) typed = event.message & charCodeMask;
		if (event.what == mouseDown || event.what == keyDown) return FALSE;
		if (event.what == updateEvt)
		{
			BeginUpdate( (WindowPtr)event.message );
			EndUpdate( (WindowPtr)event.message );
		}
	}
	return TRUE;
}

static short UDPCall( UDPParam *pb )
{
	UDPCallAsync( pb );
	while (pb->ioResult > 0) ShareTime();
	return pb->ioResult;
}

static short OpenIPP()
{
	UDPParam *pb = &callPB;
	UDPPrepare( pb, 0 );
	pb->ioCRefNum = 0;
	pb->ioNamePtr = (Ptr)"\p.IPP";
	asm { movea.l pb, a0
	      dc.w 0xA000 }
	driver = pb->ioCRefNum;
	return pb->ioResult;
}

	/* Doesn't wait. If all the packets before are still there, this one isn't sent */
static void Send( Ptr data, short length )
{
	static UDPWds wds[kSends];
	static char copies[kSends][sizeof(Feedback)];
	UDPParam *pb;
	short i;

	for (i = 0; i < kSends && sends[i].ioResult > 0; i++) ;
	if (i == kSends) return;
	BlockMove( data, copies[i], (long)length );
	wds[i].length = length;
	wds[i].ptr = copies[i];
	wds[i].end = 0;
	pb = &sends[i];
	UDPPrepare( pb, kUDPWrite );
	pb->u.send.host = server;
	pb->u.send.port = kPort;
	pb->u.send.wds = (Ptr)&wds[i];
	pb->u.send.checkSum = 1;
	UDPCallAsync( pb );
}

static void StartReading( UDPParam *pb )
{
	UDPPrepare( pb, kUDPRead );
	pb->u.receive.timeOut = 0;		/* wait for ever: a read that gives up would break their order */
	UDPCallAsync( pb );
}

/* ------------------------------------------------------------ Screen */

	/* A black window over everything, menu bar included */
static void OpenScreen()
{
	RgnHandle all = NewRgn();
	screen = *(BitMap *)(quickdraw + kScreenBits);
	menuBar = MBarHeight;
	MBarHeight = 0;
	desktop = NewRgn();
	CopyRgn( GrayRgn, desktop );
	RectRgn( all, &screen.bounds );
	UnionRgn( GrayRgn, all, GrayRgn );
	DisposeRgn( all );
	window = NewWindow( 0L, &screen.bounds, "\p", TRUE, plainDBox, (WindowPtr)-1L, FALSE, 0L );
	SetPort( window );
	RectRgn( window->visRgn, &window->portRect );
	PaintRect( &window->portRect );
	TextMode( srcBic );				/* white on black */
	TextFont( 0 );
}

	/* screenBits doesn't tell: it can keep the size that a line had before the System chose the colours */
static Boolean IsBlackAndWhite()
{
	GDHandle device;
	if (*(short *)0x28E & 0x4000) return TRUE;	/* ROM85: no Color QuickDraw */
	device = *(GDHandle *)0x8A4;		/* MainDevice */
	return !device || (**(**device).gdPMap).pixelSize == 1;
}

static void CloseScreen()
{
	MBarHeight = menuBar;
	CopyRgn( desktop, GrayRgn );
	DisposeWindow( window );
	DrawMenuBar();
}

static void Say( StringPtr s, short line )
{
	MoveTo( (screen.bounds.right - StringWidth( s ))/2, screen.bounds.bottom/2 + line*20 );
	DrawString( s );
}

static void WaitClick()
{
	Say( "\pClick to quit", 4 );
	FlushEvents( everyEvent, 0 );
	while (ShareTime()) ;
}

static short length;				/* of the line being made */
static Str255 text;

static void Add( StringPtr s )
{
	short i;
	for (i = 1; i <= s[0]; i++) text[++length] = s[i];
	text[0] = length;
}

static void AddNumber( long n )
{
	if (n < 0) { text[++length] = '-'; n = -n; }
	if (n > 9) AddNumber( n/10 );
	text[++length] = '0' + n%10;
	text[0] = length;
}

	/* While we look for the server */
static void ShowServer()
{
	static unsigned char own[kMaxAddress+1];
	ip_addr address;
	Rect r;

	r = window->portRect;
	r.top = r.bottom/2 - 20;
	PaintRect( &r );
	length = 0;
	Add( typing ? "\pAddress of the server: " : "\pLooking for the server at " );
	Add( serverText );
	if (typing) Add( "\p_" );
	Say( text, 0 );
	Say( typing ? "\pThen press Return" : "\pType another address if it isn't the right one", 1 );
	length = 0;
	if (address = OwnAddress( driver ))
	{
		AddressToText( address, own );
		Add( "\pThis Mac is " );
		Add( own );
	}
	else Add( "\pThis Mac has no address: see the MacTCP control panel" );
	Say( text, 3 );
	Say( "\pClick to quit", 4 );
}

	/* In the middle of the screen. FALSE if it doesn't fit */
static Boolean PrepareScreen( short width, short height )
{
	static short lastWidth, lastHeight;
	short i;
	short left = (screen.bounds.right - width)/2 & ~31;
	short top = (screen.bounds.bottom - height)/2;

	if (left < 0 || top < 0 || width <= 0 || height <= 0 || width & 31) return FALSE;
	if (width == lastWidth && height == lastHeight) return TRUE;
	lastWidth = width;
	lastHeight = height;

	ccb.source_width = width;
	ccb.source_width8 = width/8;
	ccb.source_width32 = width/32;
	ccb.source_height = height;
	ccb.output_width8 = screen.rowBytes;
	ccb.output_width32 = screen.rowBytes/4;
	ccb.baseAddr = (unsigned char *)screen.baseAddr + left/8 + (long)screen.rowBytes*top;

	CodecInit();
	for (i = 0; i < kCodecCount; i++)
		procs[i] = CodecGetProc( i, ccb.source_width8 == ccb.output_width8, FALSE );
	return CreateOffsetTable( &ccb.offsets32, ccb.baseAddr, width, height, screen.rowBytes*8 );
}

/* ------------------------------------------------------------ Sound */

	/*
		Up to the SE, the hardware reads one sample per line of the screen, in
		the high byte of each word of a buffer. It starts with the screen.

		We are often late to fill the buffer at that moment, as the network
		interrupts us. So the main loop prepares the start of the next tick, in
		two parts, once the hardware has read that part of the buffer. The
		interrupt then only has to write the rest, and has 4 to 8 ms for it.
	*/

#define VIA(n) (*(volatile unsigned char *)(*(Ptr *)0x1D4 + (n)*512L))
#define kVIABufferB 0				/* bit 7 is 0 when the sound is on */
#define kVIATimerLow 4				/* timer 1 belongs to the sound driver, which sleeps */
#define kVIATimerHigh 5				/* decreases every 7.3 lines of the screen */
#define kVIAInterrupts 14
#define kVIATimerBit 0x40

	/* What we prepare: 6 times 16 samples after 116 lines, 11 times after 204 lines */
#define kPart1 6
#define kPastPart1 16
#define kPart2 11
#define kPastPart2 28

static Boolean directSound;
static Boolean silent;				/* the buffer has only silence */
static short silence[kSamples/2];	/* short: the address must be even */
static volatile unsigned long prepared;		/* tick whose start is in the buffer */
static volatile short preparedCount;		/* times 16 samples */
static unsigned char timerInterrupt;
	/* Real network cards may block our interrupt for long: we have to know.
	   Times are in units of the timer: a tick is 51 of them, 16.6 ms */
static short longest;
static long veryLate;
#define kVeryLate 76				/* the start of the sound was wrong */
#define kDriverVeryLate 102			/* the sound driver had nothing left to play */

static void MeasureTick( short limit )
{
	short elapsed = 0xFF - VIA( kVIATimerHigh );
	if (tick && elapsed > longest) longest = elapsed;
	if (tick && elapsed >= limit) veryLate++;
	VIA( kVIATimerLow ) = 0xFF;
	VIA( kVIATimerHigh ) = 0xFF;		/* starts it */
}

static Boolean HasDirectSound()
{
	SysEnvRec env, *e = &env;
	short error;
	asm { movea.l e, a0
	      moveq #1, d0
	      dc.w 0xA090				/* SysEnvirons */
	      move.w d0, error }
	if (error) return FALSE;
	return env.machineType >= env512KE && env.machineType <= envSE;
}

	/* The other byte drives the floppy speed on some Macs: movep leaves it alone.
	   Copies 16 samples, count times, from the one at position first */
static void CopySamples( Ptr source, short first, short count )
{
	Ptr buffer = *(Ptr *)0x266 + first*2;	/* SoundBase */
	source += first;
	asm
	{
		movea.l	source, a0
		movea.l	buffer, a1
		move.w	count, d1
		subq.w	#1, d1
@loop:
		move.l	(a0)+, d0
		movep.l	d0, 0(a1)
		move.l	(a0)+, d0
		movep.l	d0, 8(a1)
		move.l	(a0)+, d0
		movep.l	d0, 16(a1)
		move.l	(a0)+, d0
		movep.l	d0, 24(a1)
		lea		32(a1), a1
		dbra	d1, @loop
	}
}

	/* The samples of a tick, from 16 times first */
static void CopySound( Ptr source, short first )
{
	Ptr buffer = *(Ptr *)0x266;
	CopySamples( source, first*16, 23 - first );
	buffer[368*2] = source[368];
	buffer[369*2] = source[369];
}

	/* The hardware plays the buffer again and again, until we change it */
static void Silence()
{
	if (!directSound || silent) return;
	CopySound( (Ptr)silence, 0 );
	silent = TRUE;
}

static void StartDirect()
{
	short i;
	if (!directSound) return;
	for (i = 0; i < kSamples/2; i++) silence[i] = 0x8080;
	silent = FALSE;
	Silence();
	timerInterrupt = VIA( kVIAInterrupts ) & kVIATimerBit;
	VIA( kVIAInterrupts ) = kVIATimerBit;	/* off */
	VIA( kVIABufferB ) &= 0x7F;
}

static void StopDirect()
{
	if (!directSound) return;
	Silence();
	VIA( kVIABufferB ) |= 0x80;
	if (timerInterrupt) VIA( kVIAInterrupts ) = 0x80 | kVIATimerBit;
}

/* ------------------------------------------------------------ Playing */

static void DrawPacket( Packet *p, short size )
{
	short soundSize = p->soundTicks * kSoundTick;
	char *video = p->data + soundSize;
	short codec;
	size -= kPacketHeader + soundSize;
	if (size == 0 && soundSize == 0) { ended = TRUE; return; }
	if (size < 4) return;
	codec = video[3];
	if (codec < 0 || codec >= kCodecCount) { badVideo++; return; }
	(procs[codec])( video + 4, &ccb );
}

	/* The samples of a tick. 0 without sound, or if we don't have them */
static Ptr FindSound( unsigned long when )
{
	unsigned long s;
	for (s = nextSeq; s <= lastSeq; s++)
	{
		Slot *slot = &slots[(short)s & kSlots-1];
		register Packet *p;
		unsigned long i;
		if (slot->state == kEmpty) continue;
		p = slot->p;
		if (p->tick > when) break;
		i = when - p->tick - p->soundLead;
		if (i < p->soundTicks) return p->data + (short)i*kSoundTick + kSoundHeader;
	}
	return 0L;
}

	/* How much of the next tick we should have prepared, times 16 samples */
static short PreparedGoal()
{
	short elapsed = 0xFF - VIA( kVIATimerHigh );
	return elapsed >= kPastPart2 ? kPart2 : elapsed >= kPastPart1 ? kPart1 : 0;
}

	/* From the main loop, all the time. When it is the moment, writes the start of the next tick */
static void PrepareSound()
{
	short level, goal, done;
	Ptr sound;
	if (!directSound || !playing || (prepared > tick && preparedCount == kPart2) || !PreparedGoal()) return;

		/* Not during our interrupt. The network can still interrupt us */
	asm { dc.w 0x40C0				/* move sr,d0 */
	      move.w d0, level
	      dc.w 0x007C, 0x0100 }		/* ori #$0100,sr */
	goal = PreparedGoal();
	done = prepared > tick ? preparedCount : 0;
	if (goal > done && (sound = FindSound( tick + 1 )))
	{
		CopySamples( sound, done*16, goal - done );
		prepared = tick + 1;
		preparedCount = goal;
		silent = FALSE;
	}
	asm { move.w level, d0
	      dc.w 0x46C0 }				/* move d0,sr */
}

	/* After a cut, new packets may come before the lost ones are sent again */
static Boolean HasHoles()
{
	unsigned long s;
	for (s = drawSeq; s <= lastSeq; s++)
		if (slots[(short)s & kSlots-1].state != kWaiting) return TRUE;
	return FALSE;
}

	/* At each tick: can the one after this one play? If not, it is a pause */
static Boolean MayAdvance( unsigned long from )
{
	quiet++;
	if (lastTick <= from)			/* nothing left */
	{
		if (playing && !endKnown) pauses++;
		playing = FALSE;			/* until the reserve is full again */
	}
	else if (!playing)
		playing = quiet > kQuiet
			|| ((lastTick + kMaxSoundTicks - 1 >= from + delay		/* the last ticks may have no packet of their own */
				|| lastSeq + 1 - nextSeq >= kSlots || endKnown) && !HasHoles());
	return playing;
}

	/* The interrupt of the screen: 60 times per second */
static void PlayTick()
{
	Ptr sound;

	if (directSound) MeasureTick( kVeryLate );
	if (!MayAdvance( tick )) { Silence(); return; }
	tick++;
	if (!directSound) return;
	if (sound = FindSound( tick ))
	{
		CopySound( sound, prepared == tick ? preparedCount : 0 );
		silent = FALSE;
	}
	else Silence();					/* none, or its packet is lost */
}

	/*
		On the other Macs, the sound driver plays the samples, straight from the
		packet, and calls us when it is done. It always has two ticks: one that
		plays, and the next one. So we can be late by a tick. It is the clock.
	*/

#define kSoundDriver (-4)

typedef struct { long myA5; ParamBlockRec pb; unsigned long plays; } Write;	/* plays: a tick, or 0 for a pause */
static Write writes[2];
static struct { short mode; long rate; short samples[kSamples/2]; } driverSilence;
static unsigned long queued;		/* the last tick we gave to the driver */
static volatile Boolean stopping, driverFailed;
static Boolean driverSound;

static pascal void WriteDone();

static void QueueSound( Write *w )
{
	ParamBlockRec *pb = &w->pb;
	Ptr sound = 0L;
	w->plays = 0;
	if (MayAdvance( queued ))
	{
		w->plays = ++queued;
		sound = FindSound( queued );
	}
	pb->ioParam.ioRefNum = kSoundDriver;
	pb->ioParam.ioBuffer = sound ? sound - kSoundHeader : (Ptr)&driverSilence;
	pb->ioParam.ioReqCount = kSamples;
	pb->ioParam.ioCompletion = (ProcPtr)WriteDone;
	asm { movea.l pb, a0
	      dc.w 0xA403 }				/* Write, without waiting */
}

	/* The interrupt of the sound driver. The other write starts now */
static pascal void WriteDone()
{
	Write *w;
	asm { move.l a5, -(a7)
	      move.l -4(a0), a5
	      subq.l #4, a0
	      move.l a0, w }
	MeasureTick( kDriverVeryLate );
	if (w->pb.ioParam.ioResult < 0) driverFailed = TRUE;
	else if (!stopping)
	{
		Write *other = w == &writes[0] ? &writes[1] : &writes[0];
		if (other->plays) tick = other->plays;
		QueueSound( w );
	}
	asm { move.l (a7)+, a5 }
}

static void StartDriver()
{
	short i;
	driverSound = TRUE;
	for (i = 0; i < 2; i++)
	{
		writes[i].myA5 = *(long *)0x904;
		QueueSound( &writes[i] );
	}
}

static void StopDriver()
{
	long start = TickCount();
	stopping = TRUE;
	while ((writes[0].pb.ioParam.ioResult > 0 || writes[1].pb.ioParam.ioResult > 0) && TickCount() - start < 60) ;
}

	/*
		From version 3, the Sound Manager starts and stops a sound at each write
		to the sound driver: a click per tick. So we give it two buffers of one
		tick, that it plays in turn without a stop. Version 2 is too slow for
		that. See "Playback Sound.c" in MacFlim.

		It asks for two or three buffers in a row, then for none during that
		time. So the interrupt of the screen counts the ticks for the picture,
		and only follows the sound.
	*/

static SndChannelPtr channel;		/* 0 if we don't use it */
static SndDoubleBufferHeader buffers;

	/* What we keep in each buffer */
#define kBufferA5 0
#define kBufferPlays 1				/* a tick, or 0 for a pause */

static volatile unsigned long heard;	/* the last tick that the Sound Manager began */
#define kBurst 4					/* the picture is never later than that, in ticks */

static Ptr ToolAddress( short trap )
{
	Ptr address;
	asm { move.w trap, d0
	      dc.w 0xA746				/* GetToolTrapAddress */
	      move.l a0, address }
	return address;
}

static Boolean HasSoundManager3()
{
	NumVersion version;
	if (ToolAddress( 0xA800 ) == ToolAddress( 0xA89F )) return FALSE;	/* no _SoundDispatch */
	version = SndSoundManagerVersion();
	return *(unsigned char *)&version >= 3;
}

static void FillBuffer( SndDoubleBufferPtr buffer )
{
	Ptr sound = 0L;
	buffer->dbUserInfo[kBufferPlays] = 0;
	if (stopping) buffer->dbFlags |= dbLastBuffer;
	else if (MayAdvance( queued ))
	{
		buffer->dbUserInfo[kBufferPlays] = ++queued;
		sound = FindSound( queued );
	}
	BlockMove( sound ? sound : (Ptr)driverSilence.samples, (Ptr)buffer->dbSoundData, (long)kSamples );
	buffer->dbNumFrames = kSamples;
	buffer->dbFlags |= dbBufferReady;
}

	/* The interrupt of the Sound Manager. The other buffer starts now */
static pascal void BufferDone( SndChannelPtr from, SndDoubleBufferPtr buffer )
{
	SndDoubleBufferPtr other;
	asm { move.l a5, -(a7)
	      movea.l buffer, a0
	      movea.l 8(a0), a5 }		/* kBufferA5 */
	other = buffers.dbhBufferPtr[buffer == buffers.dbhBufferPtr[0]];
	if (other->dbUserInfo[kBufferPlays]) heard = other->dbUserInfo[kBufferPlays];
	FillBuffer( buffer );
	asm { move.l (a7)+, a5 }
}

	/* The interrupt of the screen, when the Sound Manager plays */
static void FollowSound()
{
	MeasureTick( kDriverVeryLate );
	if (tick < heard) tick++;
	if (tick + kBurst < heard) tick++;
}

static Boolean StartManager()
{
	short i;
	if (!HasSoundManager3()) return FALSE;
	buffers.dbhNumChannels = 1;
	buffers.dbhSampleSize = 8;
	buffers.dbhSampleRate = rate22khz;
	buffers.dbhDoubleBack = (ProcPtr)BufferDone;
	for (i = 0; i < 2; i++)
	{
		SndDoubleBufferPtr buffer = (SndDoubleBufferPtr)NewPtrClear( sizeof(SndDoubleBuffer) + kSamples );
		if (!(buffers.dbhBufferPtr[i] = buffer)) return FALSE;
		buffer->dbUserInfo[kBufferA5] = *(long *)0x904;
	}
	if (SndNewChannel( &channel, sampledSynth, initMono, 0L )) { channel = 0L; return FALSE; }
	for (i = 0; i < 2; i++) FillBuffer( buffers.dbhBufferPtr[i] );
	if (SndPlayDoubleBuffer( channel, &buffers ))
	{
		SndDisposeChannel( channel, TRUE );
		channel = 0L;
		return FALSE;
	}
	return TRUE;
}

static void StopManager()
{
	stopping = TRUE;
	SndDisposeChannel( channel, TRUE );
}

	/* From the main loop: gives back the packets that were drawn, once their sound is over */
static void FreeSlots()
{
	unsigned long now = tick;
	while (nextSeq < drawSeq)
	{
		Slot *slot = &slots[(short)nextSeq & kSlots-1];
		if (slot->state == kDrawn && slot->p->soundTicks
			&& slot->p->tick + slot->p->soundLead + slot->p->soundTicks > now) return;
		slot->state = kEmpty;
		nextSeq++;
	}
}

	/* From the main loop: draws one packet of this tick. FALSE if there is none left */
static Boolean DrawNext()
{
	unsigned long s, now = tick;
	for (s = drawSeq; s <= lastSeq; s++)
	{
		Slot *slot = &slots[(short)s & kSlots-1];
		if (slot->state != kWaiting) continue;
		if (slot->p->tick > now) return FALSE;
		if (slot->p->tick < now) lateImages++;
		DrawPacket( slot->p, slot->size );
		slot->state = kDrawn;
		drawSeq = s + 1;
		return TRUE;
	}
	return FALSE;
}

static pascal void DoVBL()
{
	asm { move.l a5, -(a7)
	      move.l -4(a0), a5 }
	task.vbl.vblCount = 1;
	if (channel) FollowSound();
	else PlayTick();
	asm { move.l (a7)+, a5 }
}

static short StartScreen()
{
	task.myA5 = *(long *)0x904;
	task.vbl.qType = vType;
	task.vbl.vblAddr = (ProcPtr)DoVBL;
	task.vbl.vblCount = 1;
	task.vbl.vblPhase = 0;
	return VInstall( (QElemPtr)&task.vbl );
}

static short StartPlaying()
{
	short i, error;
	StartDirect();
	if (directSound) return StartScreen();
	driverSilence.rate = 0x10000;
	for (i = 0; i < kSamples/2; i++) driverSilence.samples[i] = 0x8080;
	queued = tick;
	heard = tick;
	if (!StartManager())
	{
		StartDriver();
		return 0;
	}
	if (error = StartScreen()) StopManager();
	return error;
}

static void StopPlaying()
{
	if (channel) StopManager();
	if (driverSound) StopDriver();
	else VRemove( (QElemPtr)&task.vbl );
	StopDirect();
}

	/* Keeps a copy of the packet until its tick */
static void Keep( Packet *p, short size )
{
	Slot *slot;
	short level, kept = FALSE;

	if (p->session != session || size > kPacketSize || p->seq == 0
		|| p->soundTicks + p->soundLead > kMaxSoundTicks || size < kPacketHeader + p->soundTicks*kSoundTick) { refused++; return; }
	received++;
	bytes += size;
	if (got[(short)p->seq & 255] == p->seq) return;		/* we have it already */
		/* Too late: the server thinks we never got it. Drawing it would damage the picture */
	if (p->tick <= tick || p->seq < drawSeq) { late++; return; }
	FreeSlots();
	if (p->seq - nextSeq >= kSlots) { refused++; return; }

	slot = &slots[(short)p->seq & kSlots-1];
	BlockMove( (Ptr)p, (Ptr)slot->p, (long)size );
	slot->size = size;

		/* The interrupt may have started its tick meanwhile */
	asm { dc.w 0x40C0				/* move sr,d0 */
	      move.w d0, level
	      dc.w 0x007C, 0x0700 }		/* ori #$0700,sr */
	if (p->tick > tick)
	{
		slot->state = kWaiting;
		if (p->seq > lastSeq) lastSeq = p->seq;
		if (p->tick > lastTick) lastTick = p->tick;
		if (size == kPacketHeader) endKnown = TRUE;
		quiet = 0;
		kept = TRUE;
	}
	asm { move.w level, d0
	      dc.w 0x46C0 }				/* move d0,sr */

	if (kept) got[(short)p->seq & 255] = p->seq;
	else late++;
}

static void SendFeedback()
{
	static Feedback feedback;
	short i;
	unsigned long seq;
	unsigned char bit = 1, *h = feedback.history;
	feedback.magic = kMagicFeedback;
	feedback.session = session;
	feedback.tick = tick;			/* first: what we get from now on is for later ticks */
	FreeSlots();
	feedback.room = kSlots - (short)(lastSeq + 1 - nextSeq);
	feedback.last = lastSeq;
	for (i = 0; i < kHistory/8; i++) h[i] = 0;
	for (i = 0, seq = lastSeq; i < kHistory && seq; i++, seq--)
	{
		if (got[(short)seq & 255] == seq) *h |= bit;
		if (!(bit <<= 1)) { bit = 1; h++; }
	}
	Send( (Ptr)&feedback, sizeof(feedback) );
}

static void SendHello()
{
	static Hello hello;
	hello.magic = kMagicHello;
	hello.version = kVersion;
	hello.width = 512;
	hello.height = 342;
	hello.byterate = directSound ? kPlusByterate : kByterate;
	hello.codecCount = 2;			/* not kInvert: losing one would leave the whole screen inverted */
	hello.codecs[0] = kZ32;
	hello.codecs[1] = kCopy;
	hello.delay = kDelay;
	Send( (Ptr)&hello, sizeof(hello) );
}

	/* Until the flim is over, or a click */
static void Play()
{
		/* First, a second with nothing to do, in the same loop: this is what a free processor counts */
	Boolean measuring = TRUE;
	Boolean ready = TRUE;			/* the server answered */
	long next;						/* when to send again */
	short i = 0;					/* reads end in the order they were made */
	UDPParam *pb;

	next = TickCount();
	while (TickCount() == next) ;
	next += 61;
	idle = 0;

	for (;;)
	{
		long now = TickCount();

		if (now >= next)
		{
			if (measuring)
			{
				measuring = ready = FALSE;
				baseIdle = idle < 60 ? 60 : idle;
			}
			if (ready) SendFeedback(); else if (!typing) SendHello();
			next = now + (ready ? kFeedbackEvery : kHelloEvery);
		}

		if (!ready)
		{
			if (!ShareTime())
			{
				if (!typed) return;
				ServerKey( typed );
				ShowServer();
				next = 0;
			}
		}
		else if (Button() || ended || quiet > kSilence) break;

		if (playing && !startTicks) { startTicks = now; idle = 0; }

		if (driverFailed && driverSound)	/* go on without sound */
		{
			driverSound = FALSE;
			if (StartScreen()) return;
		}
		PrepareSound();
		if (DrawNext()) continue;

		pb = &reads[i];
		if (pb->ioResult > 0 || returns[i].ioResult > 0) { idle++; continue; }

		if (pb->ioResult == 0 && pb->u.receive.len)
		{
			Ptr p = pb->u.receive.buff;
			Hello *h = (Hello *)p;
			if (ready)
			{
				if (*(long *)p == kMagicData && pb->u.receive.len >= kPacketHeader)
					Keep( (Packet *)p, pb->u.receive.len );
			}
			else if (pb->u.receive.len >= sizeof(Hello) && h->magic == kMagicAck && h->version == kVersion)
			{
				if (!PrepareScreen( h->width, h->height ))
				{
					Say( "\pThis flim is too large for this screen", 2 );
					WaitClick();
					return;
				}
				session = h->session;
				delay = h->delay;
				ready = TRUE;
				next = 0;			/* tell the server how much room we have */
				HideCursor();
				PaintRect( &window->portRect );
				if (StartPlaying()) { StopDirect(); return; }
			}

			UDPPrepare( &returns[i], kUDPBfrReturn );
			returns[i].u.receive.buff = p;
			UDPCallAsync( &returns[i] );
		}
		StartReading( pb );
		i = (i + 1) % kReads;
	}

	stopTicks = TickCount();
	StopPlaying();
		/* So that the server knows we are done */
	for (i = 0; i < 3; i++) SendFeedback();
	while (ended && TickCount() - stopTicks < kLastImage && !Button()) ;
}

static void Summary()
{
	long ticks = stopTicks - startTicks;
	if (!startTicks) return;
	if (ticks < 1) ticks = 1;
	PaintRect( &window->portRect );
	length = 0;
	AddNumber( tick ); Add( "\p ticks played, " );
	AddNumber( pauses ); Add( "\p pauses, " );
	AddNumber( lateImages ); Add( "\p late images" );
	Say( text, -1 );
	length = 0;
	AddNumber( received ); Add( "\p packets, " );
	AddNumber( late ); Add( "\p too late, " );
	AddNumber( refused + badVideo ); Add( "\p refused, " );
	AddNumber( bytes*60/ticks/1024 ); Add( "\p KB per second" );
	Say( text, 0 );
	length = 0;
	Add( "\pProcessor used: " );
	AddNumber( 100 - idle*60/ticks*100/baseIdle ); Add( "\p%" );
	Say( text, 1 );
	if (directSound || driverSound || channel)
	{
		length = 0;
		Add( "\pLongest time between two ticks: " );
		AddNumber( longest*327L/1000 ); Add( "\p ms instead of 16, " );
		AddNumber( veryLate ); Add( "\p very late" );
		Say( text, 2 );
	}
	WaitClick();
}

main()
{
	short i;

	MaxApplZone();
	InitGraf( quickdraw + kThePort );
	InitFonts();
	InitWindows();
	InitMenus();
	TEInit();
	InitDialogs( 0L );
	InitCursor();

	OpenScreen();
	if (!IsBlackAndWhite())
	{
		Say( "\pPlease set your monitor to black and white first", 0 );
		WaitClick();
		CloseScreen();
		return;
	}

		/* Takes 2 seconds on a Plus. Most flims have this size: don't let the server wait */
	(void)PrepareScreen( 512, 342 );
	directSound = HasDirectSound();
	LoadServer();

	if (OpenIPP())
	{
		Say( "\pMacTCP is needed", 2 );
		WaitClick();
	}
	else
	{
		UDPPrepare( &callPB, kUDPCreate );
		callPB.u.create.len = kBuffer;
		callPB.u.create.buff = NewPtr( kBuffer );
		for (i = 0; i < kSlots; i++) slots[i].p = (Packet *)NewPtr( kPacketSize );
		if (!callPB.u.create.buff || !slots[kSlots-1].p || UDPCall( &callPB ))
		{
			Say( "\pThe network doesn't work", 2 );
			WaitClick();
		}
		else
		{
			stream = callPB.stream;
			ShowServer();
			for (i = 0; i < kReads; i++) StartReading( &reads[i] );
			Play();
			ShowCursor();
			Summary();
			for (i = 0; i < kSends; i++) while (sends[i].ioResult > 0) ShareTime();
			UDPPrepare( &callPB, kUDPRelease );
			UDPCall( &callPB );
		}
	}

	CloseScreen();
}
