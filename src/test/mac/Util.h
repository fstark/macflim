//  Stands in for macsrc/Util.h when macsrc/Codec.c is compiled for the unit tests (see test_mac_codec.cpp).
//  Only what Codec.c needs from the Macintosh toolbox.

#ifndef TEST_MAC_UTIL_INCLUDED__
#define TEST_MAC_UTIL_INCLUDED__

typedef unsigned char Boolean;

#define TRUE 1
#define FALSE 0

//  No 'long' here: the Makefile rewrites the types of Codec.c, but not those of this file
void *MyNewPtr(int size);
void MyDisposPtr(void *p);
void BlockMove(const void *source, void *dest, int count);

#endif
