#ifndef KEYBOARD_INCLUDED__
#define KEYBOARD_INCLUDED__

//	-------------------------------------------------------------------
//	KEYBOARD HANDLING ROUTINES AND FLAGS
//	-------------------------------------------------------------------

extern Boolean gMuted;
extern Boolean gDebug;

//	-------------------------------------------------------------------
//	Checks keyboard state and set the flags variable to indicate
//	user action
//	-------------------------------------------------------------------

void CheckKeys( void );

#endif
