/*
	Counts the UDP packets this Mac can receive.

	It has no window: it says hello to the server (net_speed.py), counts
	what it receives in each phase of the test, sends its counts back and
	quits. Time not spent on the network is counted too ("idle").
*/

#include "MacUDP.h"

#define kServer 0x0A000202L			/* 10.0.2.2: the host, seen from the emulator */
#define kPort 47000
#define kMagic 0x4E53				/* 'NS' */
#define kPhases 24
#define kBuffer 65536L
#define kEnd 0x7FFF
#define kBye 0x7FFE

typedef struct { short magic; short phase; long seq; short share; } Header;

typedef struct { long packets; long bytes; long first; long last; long maxGap; long late; long idle; long error; } Count;

static struct { short magic; short phase; long baseIdle; Count counts[kPhases]; } report;

static UDPParam readPB, callPB;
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

	/* Lets the other programs run: InterSLIP needs it to connect */
static void ShareTime()
{
	EventRecord event;
	WaitNextEvent( everyEvent, &event, 1, 0L );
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
	callPB.u.send.host = kServer;
	callPB.u.send.port = kPort;
	callPB.u.send.wds = (Ptr)&wds;
	callPB.u.send.checkSum = 1;
	UDPCall( &callPB );
}

static void StartReading()
{
	UDPPrepare( &readPB, kUDPRead );
	readPB.u.receive.timeOut = 2;
	UDPCallAsync( &readPB );
}

main()
{
	long idle = 0, start, now, giveUp;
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
	StartReading();
	start = TickCount();
	while (TickCount() == start) ;
	start = TickCount();
	while (TickCount() - start < 60)
		if (readPB.ioResult <= 0) break;
		else idle++;
	report.baseIdle = idle;
	idle = 0;

	giveUp = TickCount() + 60 * 90L;
	while (TickCount() < giveUp)
	{
		if (readPB.ioResult > 0)
		{
			idle++;
			if (phase < 0 || share) ShareTime();
			continue;
		}

		if (readPB.ioResult == 0 && readPB.u.receive.len >= sizeof(Header))
		{
			Header *h = (Header *)readPB.u.receive.buff;
			if (h->magic == kMagic && h->phase >= 0 && h->phase < kPhases)
			{
				Count *c = &report.counts[h->phase];
				now = TickCount();
				share = h->share;
				if (h->phase != phase) { phase = h->phase; idle = 0; }
				if (!c->packets) c->first = now;
				else if (now - c->last > c->maxGap) c->maxGap = now - c->last;
				c->packets++;
				c->bytes += readPB.u.receive.len;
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
		else if (phase < 0)
			SendData( (Ptr)&hello, sizeof(hello) );		/* nobody answers yet */

		if (readPB.u.receive.len && readPB.ioResult == 0)
		{
			UDPPrepare( &callPB, kUDPBfrReturn );
			callPB.u.receive.buff = readPB.u.receive.buff;
			if (UDPCall( &callPB ) && phase >= 0)
				report.counts[phase].error = callPB.ioResult;
		}
		StartReading();
	}

	UDPPrepare( &callPB, kUDPRelease );
	UDPCall( &callPB );
}
