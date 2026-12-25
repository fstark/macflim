/*
	The part of MacTCP needed to send and receive UDP packets.

	MacTCP is a driver (.IPP): each call is a Control call with a
	parameter block. Written with inline traps, so it needs no library.
*/

typedef unsigned long ip_addr;

typedef struct { Ptr buff; unsigned long len; ProcPtr notify; unsigned short localPort; Ptr user; unsigned short endingPort; } UDPCreatePB;
typedef struct { unsigned short reserved; ip_addr host; unsigned short port; Ptr wds; char checkSum; char filler; unsigned short sendLength; Ptr user; unsigned short localPort; } UDPSendPB;
typedef struct { unsigned short timeOut; ip_addr host; unsigned short port; Ptr buff; unsigned short len; unsigned short secondTimeStamp; Ptr user; ip_addr destHost; unsigned short destPort; } UDPReceivePB;

typedef struct
{
	char fill12[12];
	ProcPtr ioCompletion;
	volatile short ioResult;		/* 1 while the call runs */
	Ptr ioNamePtr;
	short ioVRefNum;
	short ioCRefNum;
	short csCode;
	Ptr stream;
	union { UDPCreatePB create; UDPSendPB send; UDPReceivePB receive; char size[40]; } u;
} UDPParam;

#define kUDPCreate 20
#define kUDPRead 21
#define kUDPBfrReturn 22
#define kUDPWrite 23
#define kUDPRelease 24

typedef struct { unsigned short length; Ptr ptr; unsigned short end; } UDPWds;
