/*
	TeleFlim: plays the flim that flimstreamer sends.

	It says hello to the server, then keeps half a second of packets in
	reserve. The main loop only receives: an interrupt plays what has to be,
	60 times per second. We are the clock: we tell the server which tick we
	play and which packets we got, and it stays ahead of us.

	See docs/STREAMING-SOUND.md, and src/streaming/client_reserve.cpp for the
	same thing with its tests.

	No sound yet. Click to stop.
*/

#pragma options(!mc68020)			/* to run on a Plus too */

#include <Retrace.h>

#include "MacUDP.h"
#include "Codec.c"					/* MacFlim's own decoders */

#define kServer 0x0A000202L			/* 10.0.2.2: the host, seen from the emulator */
#define kPort 5004

#define kPacketSize 1472			/* the largest one */
#define kMaxVideo 1456				/* bytes per tick: fills a packet */
#define kSlots 64					/* packets that we can keep. A power of 2 */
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

#define kVersion 2

typedef struct
{
	long magic;
	unsigned short session;
	unsigned short soundSize;		/* header included. 0 without sound */
	unsigned long seq, tick;
	char data[2];					/* sound, then video. Without any, it is the end */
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
typedef struct { Packet *p; short size; short full; } Slot;
static Slot slots[kSlots];
static unsigned short session;
static long delay;
static unsigned long got[256];		/* numbers of the packets received, by their low byte */

	/* Changed by the interrupt */
static volatile unsigned long tick;		/* being played, from 1 */
static volatile unsigned long nextSeq = 1;	/* everything before was played, or is lost */
static volatile Boolean playing, ended, endKnown;
static volatile long quiet;				/* ticks since the last packet */
static long pauses, badVideo;

	/* Changed by the main loop, with interrupts off */
static volatile unsigned long lastSeq, lastTick;	/* the latest that we have */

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

	/* Lets the other programs run. FALSE to stop */
static Boolean ShareTime()
{
	EventRecord event;
	if (WaitNextEvent( everyEvent, &event, 1, 0L ))
	{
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
	pb->u.send.host = kServer;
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

/* ------------------------------------------------------------ Playing */

static void DrawPacket( Packet *p, short size )
{
	char *video = p->data + p->soundSize;
	short codec;
	size -= kPacketHeader + p->soundSize;
	if (size == 0 && p->soundSize == 0) { ended = TRUE; return; }
	if (size < 4) return;
	codec = video[3];
	if (codec < 0 || codec >= kCodecCount) { badVideo++; return; }
	(procs[codec])( video + 4, &ccb );
}

	/* The interrupt: 60 times per second */
static void PlayTick()
{
	unsigned long s;

	quiet++;
	if (ended) return;
	if (!playing)
	{
		if (lastSeq < nextSeq) return;
		if (lastTick < tick + delay && lastSeq + 1 - nextSeq < kSlots && !endKnown && quiet <= kQuiet) return;
		playing = TRUE;
	}
	if (lastSeq < nextSeq)
	{
		playing = FALSE;			/* pause, until the reserve is full again */
		pauses++;
		return;
	}
	tick++;
	for (s = nextSeq; s <= lastSeq; s++)
	{
		Slot *slot = &slots[(short)s & kSlots-1];
		if (!slot->full) continue;
		if (slot->p->tick > tick) break;
		DrawPacket( slot->p, slot->size );
		slot->full = FALSE;
		nextSeq = s + 1;
	}
}

static pascal void DoVBL()
{
	asm { move.l a5, -(a7)
	      move.l -4(a0), a5 }
	task.vbl.vblCount = 1;
	PlayTick();
	asm { move.l (a7)+, a5 }
}

static short StartPlaying()
{
	task.myA5 = *(long *)0x904;
	task.vbl.qType = vType;
	task.vbl.vblAddr = (ProcPtr)DoVBL;
	task.vbl.vblCount = 1;
	task.vbl.vblPhase = 0;
	return VInstall( (QElemPtr)&task.vbl );
}

	/* Keeps a copy of the packet until its tick */
static void Keep( Packet *p, short size )
{
	Slot *slot;
	short level, kept = FALSE;

	if (p->session != session || size > kPacketSize || p->seq == 0
		|| (p->soundSize != 0 && p->soundSize != 376) || size < kPacketHeader + p->soundSize) { refused++; return; }
	received++;
	bytes += size;
	if (got[(short)p->seq & 255] == p->seq) return;		/* we have it already */
		/* Too late: the server thinks we never got it. Drawing it would damage the picture */
	if (p->tick <= tick || p->seq < nextSeq) { late++; return; }
	if (p->seq - nextSeq >= kSlots) { refused++; return; }

	slot = &slots[(short)p->seq & kSlots-1];
	BlockMove( (Ptr)p, (Ptr)slot->p, (long)size );
	slot->size = size;

		/* The interrupt may have started its tick meanwhile */
	asm { dc.w 0x40C0				/* move sr,d0 */
	      move.w d0, level
	      dc.w 0x007C, 0x0700 }		/* ori #$0700,sr */
	if (p->tick > tick && p->seq >= nextSeq)
	{
		slot->full = TRUE;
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
	hello.byterate = kMaxVideo;
	hello.codecCount = 2;			/* not kInvert: losing one would leave the whole screen inverted */
	hello.codecs[0] = kZ32;
	hello.codecs[1] = kCopy;
	hello.delay = kDelay;
	Send( (Ptr)&hello, sizeof(hello) );
}

	/* Until the flim is over, or a click */
static void Play()
{
	Boolean ready = FALSE;			/* the server answered */
	long next = 0;					/* when to send again */
	short i = 0;					/* reads end in the order they were made */
	UDPParam *pb;

	for (;;)
	{
		long now = TickCount();

		if (now >= next)
		{
			if (ready) SendFeedback(); else SendHello();
			next = now + (ready ? kFeedbackEvery : kHelloEvery);
		}

		if (!ready)
		{
			if (!ShareTime()) return;
		}
		else if (Button() || ended || quiet > kSilence) break;

		if (playing && !startTicks) { startTicks = now; idle = 0; }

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
				if (StartPlaying()) return;
			}

			UDPPrepare( &returns[i], kUDPBfrReturn );
			returns[i].u.receive.buff = p;
			UDPCallAsync( &returns[i] );
		}
		StartReading( pb );
		i = (i + 1) % kReads;
	}

	stopTicks = TickCount();
	VRemove( (QElemPtr)&task.vbl );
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
	AddNumber( pauses ); Add( "\p pauses" );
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
	WaitClick();
}

	/* What the main loop counts in a second when there is nothing to do */
static void MeasureIdle()
{
	long start = TickCount(), next = start + 1000;
	while (TickCount() == start) ;
	start = TickCount();
	for (;;)
	{
		long now = TickCount();
		if (now >= next) SendHello();
		if (Button()) break;
		if (reads[0].ioResult > 0 || returns[0].ioResult > 0) baseIdle++;
		if (now - start >= 60) break;
	}
	if (baseIdle < 60) baseIdle = 60;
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
	if (screen.rowBytes*8L >= 2L*screen.bounds.right)
	{
		Say( "\pPlease set your monitor to black and white first", 0 );
		WaitClick();
		CloseScreen();
		return;
	}

		/* Takes 2 seconds on a Plus. Most flims have this size: don't let the server wait */
	(void)PrepareScreen( 512, 342 );
	Say( "\pLooking for the server...", 0 );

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
			for (i = 0; i < kReads; i++) StartReading( &reads[i] );
			MeasureIdle();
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
