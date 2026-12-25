#pragma once

//  Seek points: what a player needs to start a flim in the middle (#80)
//
//  A seek point at frame K holds the part of the screen at frame K (before
//  frame K is drawn) that the frames from K to the next seek point never
//  write. To start at the seek point that follows K, a player draws it, then
//  replays the frames from K, as fast as it can, without sound. Every screen
//  byte then holds its value at the next seek point: the last value written
//  to it since K, or its value at K, with the inversions of the frames
//  applied in both cases.
//
//  The start of the flim (the initial frame, or a black screen) is an
//  implicit seek point at frame 0 that holds the whole screen.
//
//  The seek points are computed from the frames alone, after encoding: they
//  can be added to any flim.
//
//  Seek component (type 5), big-endian:
//      2 bytes  format (0: the data of a seek point is z32 video data, packed with PackBits)
//      2 bytes  reserved (0)
//      4 bytes  count of seek points
//      count times, sorted by frame:
//          4 bytes  frame
//          4 bytes  tick at the start of that frame
//          4 bytes  size of the packed data of the seek point
//          4 bytes  size of the unpacked data
//      the packed data of each seek point, in the same order, each of even size.
//      Unpacked, it is video data with its 4-byte codec header (00 00 00 02), as a frame
//      would hold it. Runs never cross the bottom of a column.
//
//  The static parts of the screen (often a black background) are in every seek point: packing
//  makes them about ten times smaller.

#include "flim.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace macflim
{

//  Where a frame is in the movie component, and when it plays
struct movie_frame
{
    size_t offset = 0;       //  Offset of the frame in the movie component
    size_t size = 0;         //  Size of the frame
    size_t ticks = 0;        //  Number of ticks the frame is displayed
    size_t tick = 0;         //  Tick at which the frame is drawn
    size_t video_offset = 0; //  Offset of the video data (codec header) in the movie component
    size_t video_size = 0;   //  Size of the video data
};

//  Frames of a flim, from its toc and movie components
[[nodiscard]] std::vector<movie_frame> index_movie(const flim &fl);

//  Width and height of a flim, from its info component
[[nodiscard]] std::pair<size_t, size_t> flim_size(const flim &fl);

//  A range of bytes of the screen (row by row, W/8 bytes per row)
struct byte_range
{
    size_t offset;
    size_t size;
};

//  The bytes of the screen a frame's video data writes (an inversion writes nothing:
//  it keeps the information already on screen)
void video_writes(const uint8_t *video, size_t size, size_t W, size_t H, std::vector<byte_range> &out);

//  The screen of a Mac playing a flim, row by row
class replay_screen
{
    size_t W_;
    size_t H_;
    std::vector<uint8_t> bytes_;

  public:
    //  Black, as the player clears the screen (on the Mac, black is 1)
    replay_screen(size_t W, size_t H) : W_{W}, H_{H}, bytes_(W * H / 8, 0xff) {}
    explicit replay_screen(const bitmap &image);

    //  Draws a frame's video data (with its codec header)
    void apply(const uint8_t *video, size_t size);

    [[nodiscard]] size_t W() const
    {
        return W_;
    }
    [[nodiscard]] size_t H() const
    {
        return H_;
    }
    [[nodiscard]] std::vector<uint8_t> &bytes()
    {
        return bytes_;
    }
    [[nodiscard]] const std::vector<uint8_t> &bytes() const
    {
        return bytes_;
    }
    [[nodiscard]] bitmap as_bitmap() const;

    bool operator==(const replay_screen &other) const = default;
};

//  The screen a flim starts from: its initial frame, or black
[[nodiscard]] replay_screen start_screen(const flim &fl);

struct seek_point
{
    size_t frame = 0;
    size_t tick = 0;
    std::vector<uint8_t> video; //  z32 video data, with codec header (unpacked)
};

//  How to place the seek points
enum class seek_placement
{
    regular,  //  At the first frame of every interval
    smallest, //  Anywhere, at most an interval apart, to make the seek points as small as possible
              //  (counted unpacked: once packed, it does no better than regular on the flims tried)
};

//  Frames of the seek points of a flim, at most interval_ticks apart (frame 0 is never in the list)
[[nodiscard]] std::vector<size_t> choose_seek_frames(const flim &fl, const std::vector<movie_frame> &frames,
                                                     size_t interval_ticks, seek_placement placement);

//  The seek points at these frames (sorted, never 0)
[[nodiscard]] std::vector<seek_point> make_seek_points(const flim &fl, const std::vector<movie_frame> &frames,
                                                       const std::vector<size_t> &seek_frames);

//  The z32 video data that writes the longs of the screen marked in needed (one per long,
//  row by row), with their values from the screen
[[nodiscard]] std::vector<uint8_t> encode_longs(const replay_screen &screen, const std::vector<bool> &needed);

//  PackBits (as the Mac toolbox): a byte n then n+1 bytes (n in 0..127), or a byte -n then one
//  byte repeated n+1 times (n in 1..127)
[[nodiscard]] std::vector<uint8_t> pack_bits(const std::vector<uint8_t> &data);
[[nodiscard]] std::vector<uint8_t> unpack_bits(const uint8_t *data, size_t size, size_t unpacked_size);

[[nodiscard]] std::vector<uint8_t> serialize_seek_points(const std::vector<seek_point> &points);
[[nodiscard]] std::vector<seek_point> deserialize_seek_points(const std::vector<uint8_t> &data);

//  Index of the seek point to draw to reach frame n, as a player would: the last one whose
//  next seek point is at or before n. -1 for the start of the flim
[[nodiscard]] int seek_point_for(const std::vector<seek_point> &points, size_t n);

//  The screen at frame n (before frame n is drawn), reached through the seek points, from
//  any screen: draws the seek point, then replays the frames up to n. replayed is set to
//  the number of frames replayed
void seek_to(const flim &fl, const std::vector<movie_frame> &frames, const std::vector<seek_point> &points, size_t n,
             replay_screen &screen, size_t *replayed = nullptr);

} // namespace macflim
