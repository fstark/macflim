/*
	The address of the server, which the user can type.

	It is kept in a 'STR ' resource of the application, so the next launch
	finds it. Only digits: we don't ask a name server. Needs MacUDP.h
*/

#define kDefaultServer 0x0A000202L	/* 10.0.2.2: the host, seen from the emulator */
#define kServerResource 128
#define kMaxAddress 15				/* 255.255.255.255 */
#define MemErr (*(short *)0x220)

static ip_addr server = kDefaultServer;
static Boolean typing;				/* serverText isn't the address of server */
static unsigned char serverText[kMaxAddress+1];

static void AddressToText( ip_addr address, unsigned char *s )
{
	short shift, n, length = 0;
	for (shift = 24; shift >= 0; shift -= 8)
	{
		n = (short)(address >> shift) & 255;
		if (n > 99) s[++length] = '0' + n/100;
		if (n > 9) s[++length] = '0' + n/10%10;
		s[++length] = '0' + n%10;
		if (shift) s[++length] = '.';
	}
	s[0] = length;
}

	/* 0 if it isn't an address */
static ip_addr TextToAddress( unsigned char *s )
{
	ip_addr address = 0;
	short i, n = 0, digits = 0, dots = 0;
	for (i = 1; i <= s[0]; i++)
		if (s[i] == '.')
		{
			if (!digits || ++dots > 3) return 0;
			address = address << 8 | n;
			n = digits = 0;
		}
		else
		{
			if (s[i] < '0' || s[i] > '9') return 0;
			n = n*10 + s[i] - '0';
			if (++digits > 3 || n > 255) return 0;
		}
	if (!digits || dots != 3) return 0;
	return address << 8 | n;
}

static void LoadServer()
{
	Handle h = GetResource( 'STR ', kServerResource );
	ip_addr address;
	if (h && SizeResource( h ) > **(unsigned char **)h)
	{
		HLock( h );
		if (address = TextToAddress( *(unsigned char **)h )) server = address;
		HUnlock( h );
	}
	AddressToText( server, serverText );
}

static void SaveServer()
{
	Handle h = GetResource( 'STR ', kServerResource );
	long size = serverText[0] + 1;
	static UDPParam block;			/* starts like any parameter block */
	UDPParam *pb = &block;
	if (h)
	{
		SetHandleSize( h, size );
		if (MemErr) return;
		BlockMove( serverText, *h, size );
		ChangedResource( h );
	}
	else
	{
		if (!(h = NewHandle( size ))) return;
		BlockMove( serverText, *h, size );
		AddResource( h, 'STR ', kServerResource, "\p" );
	}
	UpdateResFile( CurResFile() );

		/* To the disk now: somebody may switch the Mac off */
	pb->ioNamePtr = 0L;
	pb->ioVRefNum = 0;				/* where we come from */
	asm { movea.l pb, a0
	      dc.w 0xA013 }				/* FlushVol */
}

	/* The user typed something. The first character replaces the address */
static void ServerKey( char key )
{
	if (key == '\r' || key == 3)
	{
		ip_addr address = TextToAddress( serverText );
		if (!typing) return;
		if (!address) { SysBeep( 1 ); return; }
		server = address;
		AddressToText( server, serverText );
		typing = FALSE;
		SaveServer();
	}
	else if (key == 8)
	{
		if (serverText[0]) serverText[0]--;
		typing = TRUE;
	}
	else if (key >= '0' && key <= '9' || key == '.')
	{
		if (!typing) serverText[0] = 0;
		if (serverText[0] < kMaxAddress) serverText[++serverText[0]] = key;
		typing = TRUE;
	}
}

	/* The address of this Mac, once MacTCP is open. 0 if it has none */
static ip_addr OwnAddress( short driver )
{
	static UDPParam block;
	UDPParam *pb = &block;
	pb->ioCRefNum = driver;
	pb->csCode = 15;				/* ipctlGetAddr */
	asm { movea.l pb, a0
	      dc.w 0xA004 }				/* it takes no time: we can wait */
	return pb->ioResult ? 0 : (ip_addr)pb->stream;	/* the first result is there */
}
