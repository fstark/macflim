#include "flim.hpp"

#include "errors.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <format>
#include <iostream>

namespace macflim
{

//  --- Fletcher checksum ---

void fletcher(long &checksum, const std::vector<uint8_t> &data)
{
    assert((data.size() % 2) == 0);
    for (size_t i = 0; i != data.size(); i += 2)
    {
        checksum += ((int)(data[i])) * 256 + data[i + 1];
        checksum %= 65535;
    }
}

void fletcher(long &checksum, uint16_t data)
{
    checksum += data;
    checksum %= 65535;
}

//  --- flim constructor ---

flim::flim(const std::string &comment) : comment_{comment}
{
    if (comment_.size() < COMMENT_SIZE)
        comment_.resize(COMMENT_SIZE, 0x00);
    else
        comment_ = comment_.substr(0, COMMENT_SIZE);

    comment_[0] = 'F';
    comment_[1] = 'L';
    comment_[2] = 'I';
    comment_[3] = 'M';
    comment_[4] = '\n';
}

//  --- flim::read ---

void flim::read(const file_handle &fh)
{
    FILE *f = fh.get();
    //  Read comment block
    char comment_buf[COMMENT_SIZE + 1];
    if (fread(comment_buf, 1, COMMENT_SIZE, f) != COMMENT_SIZE)
        throw flim_error("Failed to read comment block");
    comment_buf[COMMENT_SIZE] = 0;

    if (memcmp(comment_buf, "FLIM\n", 5) != 0)
        throw flim_error("Not a valid flim file (bad signature)");

    //  Keep the whole block: write() always writes COMMENT_SIZE bytes from it
    comment_.assign(comment_buf, COMMENT_SIZE);

    //  Read checksum (2 bytes, big-endian)
    uint8_t checksum_bytes[CHECKSUM_SIZE];
    if (fread(checksum_bytes, 1, CHECKSUM_SIZE, f) != CHECKSUM_SIZE)
        throw flim_error("Failed to read checksum");
    const uint8_t *cp = checksum_bytes;
    /*uint16_t stored_checksum =*/read2(cp);

    //  Read header: version (2 bytes) + component count (2 bytes)
    uint8_t header_prefix[4];
    if (fread(header_prefix, 1, 4, f) != 4)
        throw flim_error("Failed to read header");
    const uint8_t *hp = header_prefix;
    version_ = read2(hp);
    uint16_t component_count = read2(hp);

    //  Read component directory: 10 bytes per entry (type:2 + offset:4 + size:4)
    components_.resize(component_count);
    std::vector<uint8_t> dir_data(component_count * 10);
    if (fread(dir_data.data(), 1, dir_data.size(), f) != dir_data.size())
        throw flim_error("Failed to read component directory");

    const uint8_t *dp = dir_data.data();
    for (int i = 0; i < component_count; i++)
    {
        components_[i].type = read2(dp);
        components_[i].offset = read4(dp);
        components_[i].size = read4(dp);
    }

    //  Read all component data blobs
    long data_start = COMMENT_SIZE + CHECKSUM_SIZE + 4 + component_count * 10;
    blobs_.resize(component_count);
    for (int i = 0; i < component_count; i++)
    {
        blobs_[i].resize(components_[i].size);
        fseek(f, data_start + components_[i].offset, SEEK_SET);
        if (fread(blobs_[i].data(), 1, blobs_[i].size(), f) != blobs_[i].size())
            throw flim_error(std::format("Failed to read component {} data", i));
    }
}

//  --- flim::serialize_header ---

std::vector<uint8_t> flim::serialize_header() const
{
    std::vector<uint8_t> header;
    auto o = std::back_inserter(header);

    write2(o, version_);
    write2(o, components_.size());

    size_t offset = 0;
    for (size_t i = 0; i < components_.size(); i++)
    {
        write2(o, components_[i].type);
        write4(o, offset);
        write4(o, blobs_[i].size());
        offset += blobs_[i].size();
    }

    return header;
}

//  --- flim::compute_checksum ---

uint16_t flim::compute_checksum() const
{
    long checksum = 0;
    fletcher(checksum, serialize_header());

    for (auto &blob : blobs_)
    {
        fletcher(checksum, blob);
    }

    return checksum;
}

//  --- flim::write ---

static void write_or_throw(const file_handle &fh, const void *data, size_t size)
{
    if (::fwrite(data, 1, size, fh.get()) != size)
        throw io_error(std::format("Cannot write the flim ({})", std::strerror(errno)), fh.path());
}

void flim::write_u16(const file_handle &fh, uint16_t v)
{
    uint8_t bytes[] = {static_cast<uint8_t>(v / 256), static_cast<uint8_t>(v % 256)};
    write_or_throw(fh, bytes, sizeof(bytes));
}

void flim::write_bytes(const file_handle &fh, const std::vector<uint8_t> &v)
{
    write_or_throw(fh, v.data(), v.size());
}

void flim::write(const file_handle &fh) const
{
    write_or_throw(fh, comment_.c_str(), COMMENT_SIZE);
    write_u16(fh, compute_checksum());
    write_bytes(fh, serialize_header());
    for (auto &blob : blobs_)
        write_bytes(fh, blob);

    //  A full disk may only be noticed now
    if (::fflush(fh.get()) != 0)
        throw io_error(std::format("Cannot write the flim ({})", std::strerror(errno)), fh.path());
}

//  --- Building helpers ---

void flim::add_component(component_type type, std::vector<uint8_t> data)
{
    components_.push_back({static_cast<uint16_t>(type), 0, static_cast<uint32_t>(data.size())});
    blobs_.push_back(std::move(data));
}

void flim::set_component(component_type type, const std::vector<uint8_t> &data)
{
    const auto t = static_cast<uint16_t>(type);
    for (size_t i = 0; i < components_.size(); i++)
        if (components_[i].type != i)
            throw flim_error(
                std::format("Component {} is of type {}: components are not in order", i, components_[i].type));
    if (t < components_.size())
    {
        components_[t].size = static_cast<uint32_t>(data.size());
        blobs_[t] = data;
        return;
    }
    while (components_.size() < t)
        add_component(static_cast<component_type>(components_.size()), {});
    add_component(type, data);
}

void flim::add(const flim_info &fi)
{
    std::vector<uint8_t> data;
    fi.serialize(data);
    add_component(component_type::info, data);
}

void flim::add(const std::vector<frame> &frames)
{
    std::vector<uint8_t> movie_data;
    std::vector<uint8_t> toc_data;

    size_t movie_size = 0;
    for (auto &f : frames)
        movie_size += f.serialized_size();
    movie_data.reserve(movie_size);

    auto ot = std::back_inserter(toc_data);

    for (auto &f : frames)
    {
        size_t prev_size = movie_data.size();
        f.serialize(movie_data);
        size_t size = movie_data.size() - prev_size;
        if (size > frame::max_size)
            throw flim_error(std::format("Frame {} is too large for MacFlim: {} bytes, the maximum is {}",
                                         &f - frames.data(), size, frame::max_size));
        write2(ot, size);
    }

    add_component(component_type::movie, std::move(movie_data));
    add_component(component_type::toc, std::move(toc_data));
}

void flim::add_framebuffer(component_type type, const bitmap &fb, uint16_t type_field)
{
    std::vector<uint8_t> data;
    auto bi = std::back_inserter(data);
    write2(bi, type_field);
    write2(bi, fb.W());
    write2(bi, fb.H());
    auto img_data = fb.raw_values_natural<uint8_t>();
    data.insert(std::end(data), std::begin(img_data), std::end(img_data));
    add_component(type, data);
}

void flim::add_poster(const bitmap &fb)
{
    std::vector<uint8_t> data = fb.raw_values_natural<uint8_t>();
    add_component(component_type::poster, data);
}

void flim::add_initial(const bitmap &fb, bool loop_point)
{
    add_framebuffer(component_type::initial, fb, initial_format_raw | (loop_point ? initial_loop_point : 0));
}

std::optional<uint16_t> flim::initial_type() const
{
    auto *data = find_component_data(component_type::initial);
    if (!data || data->size() < 2)
        return std::nullopt;
    const uint8_t *p = data->data();
    return static_cast<uint16_t>(read2(p));
}

void flim::set_initial_loop_point(bool loop_point)
{
    for (size_t i = 0; i < components_.size(); i++)
        if (components_[i].type == static_cast<uint16_t>(component_type::initial) && blobs_[i].size() >= 2)
        {
            const uint8_t *p = blobs_[i].data();
            uint16_t type_field = read2(p);
            type_field = loop_point ? (type_field | initial_loop_point) : (type_field & ~initial_loop_point);
            blobs_[i][0] = type_field >> 8;
            blobs_[i][1] = type_field & 0xff;
            return;
        }
    throw flim_error("flim has no initial frame");
}

} // namespace macflim
