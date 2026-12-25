/*
	TeleFlim: plays the flim that flimstreamer sends.

	It says hello to the server, then draws each frame as soon as it
	arrives. The server decides when to send, and encodes what is missing
	on our screen. For that, we tell it several times a second which frames
	we displayed. See docs/STREAMING.md for the packets.

	No sound yet. Click to stop.
*/

#pragma options(!mc68020)			/* to run on a Plus too */

#include "MacUDP.h"
#include "Codec.c"					/* MacFlim's own decoders */

#define kServer 0x0A000202L			/* 10.0.2.2: the host, seen from the emulator */
#define kPort 5004

#define kMaxVideo 1460				/* with the headers, fills an Ethernet packet */
#define kBuffer 65536L				/* for the packets MacTCP received */
#define kReads 8					/* reads waiting at the same time */
#define kHistory 128				/* frames described in each feedback */

#define kHelloEvery 60				/* ticks */
#define kFeedbackEvery 6
#define kSilence 180				/* without a packet for that long, the flim is over */

#define kMagicHello 'FLMS'
#define kMagicAck 'FLMA'
#define kMagicFrame 'FLMF'
#define kMagicFeedback 'FLMR'

	/* The packets */

typedef struct
{
	long magic;
	short version, width, height, byterate;
	char dither, codecCount;
	char codecs[8];
} Hello;

typedef struct { long magic; unsigned long seq; short ticks; char video[2]; } Frame;
#define kFrameHeader 10

typedef struct { long magic; unsigned long last; unsigned char history[kHistory/8]; } Feedback;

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
static UDPParam reads[kReads], returns[kReads], callPB, sendPB;
static Ptr stream;
static short driver;

	/* What happened */
static unsigned long lastSeq;		/* last frame displayed, from 1 */
static char displayed[256];			/* by the low byte of the frame number */
static long shown, late, refused, bytes, firstTick, lastTick;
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

	/* Doesn't wait. If the packet before is still there, this one isn't sent */
static void Send( Ptr data, short length )
{
	static UDPWds wds;
	if (sendPB.ioResult > 0) return;
	wds.length = length;
	wds.ptr = data;
	wds.end = 0;
	UDPPrepare( &sendPB, kUDPWrite );
	sendPB.u.send.host = kServer;
	sendPB.u.send.port = kPort;
	sendPB.u.send.wds = (Ptr)&wds;
	sendPB.u.send.checkSum = 1;
	UDPCallAsync( &sendPB );
}

static void StartReading( UDPParam *pb )
{
	UDPPrepare( pb, kUDPRead );
	pb->u.receive.timeOut = 2;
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
	short i;
	short left = (screen.bounds.right - width)/2 & ~31;
	short top = (screen.bounds.bottom - height)/2;

	if (left < 0 || top < 0 || width <= 0 || height <= 0 || width & 31) return FALSE;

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

static void DrawFrame( Frame *f, short size )
{
	short codec = f->video[3];
	unsigned long seq = f->seq;

		/* Each frame starts from the screen the one before left. The server
		   thinks we never got a late one: drawing it would damage the picture */
	if (seq <= lastSeq) { late++; return; }
	if (size < kFrameHeader + 4 || codec < 0 || codec >= kCodecCount) { refused++; return; }

	(procs[codec])( f->video + 4, &ccb );

	if (seq - lastSeq > 256) lastSeq = seq - 256;
	while (++lastSeq < seq) displayed[lastSeq & 255] = 0;
	displayed[seq & 255] = 1;

	lastTick = TickCount();
	if (!shown++) { firstTick = lastTick; idle = 0; }
	bytes += size;
}

static void SendFeedback()
{
	static Feedback feedback;
	short i;
	if (sendPB.ioResult > 0) return;
	feedback.magic = kMagicFeedback;
	feedback.last = lastSeq;
	for (i = 0; i < kHistory/8; i++) feedback.history[i] = 0;
	for (i = 0; i < kHistory && i < lastSeq; i++)
		if (displayed[(lastSeq - i) & 255]) feedback.history[i >> 3] |= 1 << (i & 7);
	Send( (Ptr)&feedback, sizeof(feedback) );
}

static void SendHello()
{
	static Hello hello;
	hello.magic = kMagicHello;
	hello.version = 1;
	hello.width = 512;
	hello.height = 342;
	hello.byterate = kMaxVideo;
	hello.codecCount = 4;
	hello.codecs[0] = kZ32;
	hello.codecs[1] = kInvert;
	hello.codecs[2] = kCopy;
	hello.codecs[3] = kNull;
	Send( (Ptr)&hello, 22 );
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
			if (!ready) SendHello();
			else if (shown) SendFeedback();
			next = now + (ready ? kFeedbackEvery : kHelloEvery);
		}

		if (!ready)
		{
			if (!ShareTime()) return;
		}
		else if (Button() || shown && now - lastTick > kSilence) return;

		pb = &reads[i];
		if (pb->ioResult > 0 || returns[i].ioResult > 0) { idle++; continue; }

		if (pb->ioResult == 0 && pb->u.receive.len)
		{
			Ptr p = pb->u.receive.buff;
			if (pb->u.receive.len >= 22 && *(long *)p == kMagicAck && !ready)
			{
				if (!PrepareScreen( ((Hello *)p)->width, ((Hello *)p)->height ))
				{
					Say( "\pThis flim is too large for this screen", 2 );
					WaitClick();
					return;
				}
				ready = TRUE;
				HideCursor();
				PaintRect( &window->portRect );
			}
			else if (*(long *)p == kMagicFrame && ready)
				DrawFrame( (Frame *)p, pb->u.receive.len );

			UDPPrepare( &returns[i], kUDPBfrReturn );
			returns[i].u.receive.buff = p;
			UDPCallAsync( &returns[i] );
		}
		StartReading( pb );
		i = (i + 1) % kReads;
	}
}

static void Summary()
{
	long ticks = lastTick - firstTick;
	if (!shown) return;
	if (ticks < 1) ticks = 1;
	PaintRect( &window->portRect );
	length = 0;
	AddNumber( shown ); Add( "\p frames shown, " );
	AddNumber( lastSeq - shown ); Add( "\p lost, " );
	AddNumber( late + refused ); Add( "\p ignored" );
	Say( text, -1 );
	length = 0;
	AddNumber( ticks/60 ); Add( "\p seconds, " );
	AddNumber( bytes*60/ticks/1024 ); Add( "\p KB per second" );
	Say( text, 0 );
	length = 0;
		/* After the last frame, we were idle: not part of the flim */
	idle -= (TickCount() - lastTick)*(baseIdle/60);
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
		if (Button() || shown && now - lastTick > kSilence) break;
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
		if (!callPB.u.create.buff || UDPCall( &callPB ))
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
			UDPPrepare( &callPB, kUDPRelease );
			UDPCall( &callPB );
		}
	}

	CloseScreen();
}
