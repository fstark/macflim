#include "Keyboard.h"

//	-------------------------------------------------------------------
//	INCLUDES
//	-------------------------------------------------------------------

#include "Config.h"
#include "Machine.h"
#include "Util.h"

//	-------------------------------------------------------------------
//	Checks for debug
//	-------------------------------------------------------------------

static Boolean CheckDebug( unsigned char *keys )
{
		//	Starts at TRUE: a key down at the start must be released
		//	before it counts
	static Boolean debugged = TRUE;
	Boolean old_state = debugged;

	debugged = TestKey( keys, 0x2 );		//	'd'

	if (!old_state && debugged)
		return TRUE;	//	TRANSITION
	
	return FALSE;
}

//	-------------------------------------------------------------------
//	Checks for mute
//	-------------------------------------------------------------------

static Boolean CheckMute( unsigned char *keys )
{
#define kMute 	0x1	//	's' key

	static Boolean muted = TRUE;	//	See CheckDebug
	Boolean old_state = muted;
	
	muted = TestKey( keys, kMute );

	if (!old_state && muted)
		return TRUE;	//	TRANSITION
	
	return FALSE;
}

//	-------------------------------------------------------------------
//	Check keys status
//	Toggles gMuted and gDebug
//	(the playback controls are read at interrupt time, see Playback.h)
//	-------------------------------------------------------------------

Boolean gMuted = FALSE;
Boolean gDebug;

void CheckKeys( void )
{
	unsigned char theKeys[16];

	GetKeys( theKeys );

		//	We don't support sound in the minimal version
	if (!MachineIsMinimal())
	{
		if (CheckMute( theKeys ))
			gMuted = !gMuted;
	}

	if (CheckDebug( theKeys ))
		 gDebug = !gDebug;
}
