/*
	Counts the UDP packets this Mac can receive.

	It says hello to the server (net_speed.py), counts what it receives in
	each phase of the test, sends its counts back and quits. The results are
	on the server. Time not spent on the network is counted too ("idle").
*/

#pragma options(!mc68020)			/* to run on a Plus too */

#include "MacUDP.h"
#include "ServerAddress.h"

#define kPort 47000
#define kMagic 0x4E53				/* 'NS' */
#define kPhases 24
#define kBuffer 65536L
#define kReads 8					/* reads waiting at the same time */
#define kEnd 0x7FFF
#define kBye 0x7FFE

typedef struct { short magic; short phase; long seq; short share; } Header;

typedef struct { long packets; long bytes; long first; long last; long maxGap; long late; long idle; long error; } Count;

static struct { short magic; short phase; long baseIdle; Count counts[kPhases]; } report;

	/* MacTCP ends some calls only at the next VBL: waiting for each of them
	   would limit us to a few packets per tick. So several reads wait at once. */
static UDPParam reads[kReads], returns[kReads], callPB;
static char quickdraw[206];			/* QuickDraw's globals */
static Ptr stream;
static short driver;
static short share;					/* share time during the test too: asked by the server */
static short phase = -1;			/* -1 until the first packet of the test */

static void UDPCallAsync( UDPParam *pb )
{
	asm { movea.l pb, a0
	      dc.w 0xA404 }
}

static WindowPtr window;
static Boolean quit, changed;		/* changed: the address of the server */

static void DrawAt( StringPtr s, unsigned char *address, short line )
{
	MoveTo( 12, line*18 );
	DrawString( s );
	if (address) DrawString( address );
}

static void DrawWindow()
{
	static unsigned char own[kMaxAddress+1];
	SetPort( window );
	EraseRect( &window->portRect );
	DrawAt( typing ? "\pAddress of the server: " : phase < 0 ? "\pLooking for the server at " : "\pTesting with ", serverText, 1 );
	if (typing) DrawString( "\p_" );
	DrawAt( typing ? "\pThen press Return" : "\pType another address if it isn't the right one", 0L, 2 );
	AddressToText( OwnAddress( driver ), own );
	DrawAt( "\pThis Mac is ", own, 4 );
	DrawAt( "\pClick here to quit", 0L, 5 );
}

	/* Lets the other programs run: InterSLIP needs it to connect */
static void ShareTime()
{
	EventRecord event;
	if (!WaitNextEvent( everyEvent, &event, 1, 0L )) return;
	if (event.what == updateEvt && (WindowPtr)event.message == window)
	{
		BeginUpdate( window );
		DrawWindow();
		EndUpdate( window );
	}
	if (event.what == mouseDown)
	{
		WindowPtr w;
		if (FindWindow( event.where, &w ) == inContent && w == window) quit = TRUE;
	}
	if (event.what == keyDown && phase < 0)
	{
		ServerKey( event.message & charCodeMask );
		DrawWindow();
		changed = TRUE;
	}
}

	/* Never waits inside MacTCP: before the first packet, the link may be down */
static short UDPCall( UDPParam *pb )
{
	UDPCallAsync( pb );
	while (pb->ioResult > 0)
		if (phase < 0 || share) ShareTime();
	return pb->ioResult;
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

static Ptr NewBlock( long size )
{
	Ptr p;
	asm { move.l size, d0
	      dc.w 0xA11E
	      move.l a0, p }
	return p;
}

static void SendData( Ptr data, short length )
{
	static UDPWds wds;
	wds.length = length;
	wds.ptr = data;
	wds.end = 0;
	UDPPrepare( &callPB, kUDPWrite );
	callPB.u.send.host = server;
	callPB.u.send.port = kPort;
	callPB.u.send.wds = (Ptr)&wds;
	callPB.u.send.checkSum = 1;
	UDPCall( &callPB );
}

static void StartReading( UDPParam *pb )
{
	UDPPrepare( pb, kUDPRead );
	pb->u.receive.timeOut = 2;
	UDPCallAsync( pb );
}

main()
{
	long idle = 0, start, now, giveUp;
	Rect r;
	short i, next = 0;				/* reads end in the order they were made */
	UDPParam *pb;
	Header hello;

	MaxApplZone();
	InitGraf( quickdraw + sizeof(quickdraw) - 4 );	/* the address of thePort, the last one */
	InitFonts();
	InitWindows();
	InitMenus();
	TEInit();
	InitDialogs( 0L );
	InitCursor();

	for (start = TickCount(); TickCount() - start < 300; )
		ShareTime();				/* let the Finder finish starting */

	if (OpenIPP()) { SysBeep( 1 ); return; }

	LoadServer();
	SetRect( &r, 60, 80, 450, 180 );
	window = NewWindow( 0L, &r, "\pNetSpeed", TRUE, noGrowDocProc, (WindowPtr)-1L, FALSE, 0L );
	DrawWindow();

	UDPPrepare( &callPB, kUDPCreate );
	callPB.u.create.len = kBuffer;
	callPB.u.create.buff = NewBlock( kBuffer );
	if (!callPB.u.create.buff || UDPCall( &callPB )) { SysBeep( 1 ); return; }
	stream = callPB.stream;

	hello.magic = kMagic;
	hello.phase = 0;
	hello.seq = 0;
	hello.share = 0;
	report.magic = kMagic;
	report.phase = kEnd;

	SendData( (Ptr)&hello, sizeof(hello) );

		/* What the loop counts in a second when nothing arrives */
	for (i = 0; i < kReads; i++) StartReading( &reads[i] );
	start = TickCount();
	while (TickCount() == start) ;
	start = TickCount();
	while (TickCount() - start < 60)
		if (reads[0].ioResult <= 0 || returns[0].ioResult > 0) break;
		else idle++;
	report.baseIdle = idle;
	idle = 0;

	giveUp = TickCount() + 60 * 90L;
	while (TickCount() < giveUp && !quit)
	{
		if (changed) { changed = FALSE; giveUp = TickCount() + 60 * 90L; }
		pb = &reads[next];
		if (pb->ioResult > 0 || returns[next].ioResult > 0)
		{
			idle++;
			if (phase < 0 || share) ShareTime();
			continue;
		}

		if (pb->ioResult == 0 && pb->u.receive.len >= sizeof(Header))
		{
			Header *h = (Header *)pb->u.receive.buff;
			if (h->magic == kMagic && h->phase >= 0 && h->phase < kPhases)
			{
				Count *c = &report.counts[h->phase];
				now = TickCount();
				share = h->share;
				if (h->phase != phase) { phase = h->phase; idle = 0; }
				if (!c->packets) c->first = now;
				else if (now - c->last > c->maxGap) c->maxGap = now - c->last;
				c->packets++;
				c->bytes += pb->u.receive.len;
				c->last = now;
				c->idle = idle;
				if (h->seq < c->late) report.phase = 0;		/* out of order */
				c->late = h->seq;
			}
			else if (h->magic == kMagic && h->phase == kEnd)
			{
				share = 1;		/* the test is over */
				SendData( (Ptr)&report, sizeof(report) );
			}
			else if (h->magic == kMagic && h->phase == kBye)
				break;
		}
		else if (phase < 0 && !typing)
			SendData( (Ptr)&hello, sizeof(hello) );		/* nobody answers yet */

		if (pb->u.receive.len && pb->ioResult == 0)
		{
			if (returns[next].ioResult && phase >= 0)
				report.counts[phase].error = returns[next].ioResult;
			UDPPrepare( &returns[next], kUDPBfrReturn );
			returns[next].u.receive.buff = pb->u.receive.buff;
			UDPCallAsync( &returns[next] );
		}
		StartReading( pb );
		next = (next + 1) % kReads;
	}

	UDPPrepare( &callPB, kUDPRelease );
	UDPCall( &callPB );
}
