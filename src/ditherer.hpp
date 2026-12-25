#pragma once

#include "dithering_parameters.hpp"
#include "errors.hpp"
#include "grayscale.hpp"
#include "watermark.hpp"

#include <cstddef>

namespace macflim
{

/// Dithers source into dest. With error diffusion, stability keeps dots where they were in the previous image
inline void dither_image(grayscale &dest, const grayscale &source, const grayscale &previous,
                         const dithering_parameters &dp, float stability)
{
    if (dp.dither == grayscale::dithering::error_diffusion)
        error_diffusion(dest, source, previous, stability, *get_error_diffusion_by_name(dp.error_algorithm),
                        dp.error_bleed, dp.error_bidi);
    else if (dp.dither == grayscale::dithering::ordered)
        ordered_dither(dest, source, previous);
    else if (dp.dither == grayscale::dithering::blue_noise)
        blue_noise_dither(dest, source, previous);
    else
        throw config_error("Unknown dithering option", std::to_string(static_cast<int>(dp.dither)));
}

/// This will dither a series of images, using the previous ones to minimize artifacts
/// Size of the output is the same as the size of the initial image
class ditherer
{
    size_t W_, H_;             //  Width and height of the generated image
    grayscale dithered_image_; //  The currently dithered image
                               //  The initial grayscale defines the size of all future images

    const dithering_parameters dp_;

  public:
    ditherer(const grayscale &initial_image, const dithering_parameters &dp)
        : W_{initial_image.W()}, H_{initial_image.H()}, dithered_image_{initial_image}, dp_{dp}
    {
    }

    [[nodiscard]] size_t W() const
    {
        return W_;
    }
    [[nodiscard]] size_t H() const
    {
        return H_;
    }

    /// Dither the grayscale according to the parameters
    void dither(const grayscale &img)
    {
        grayscale resized_image(W_, H_); //  note: was 512x342
        copy(resized_image, img, dp_.bars, dp_.anchor_x, dp_.anchor_y);

        //  We filter the grayscale of the "right size", for things like corners, etc...
        grayscale filtered_image = filter(resized_image, dp_.filters.c_str());

        grayscale dithered_image(W_, H_); //  The next dithered image

        dither_image(dithered_image, filtered_image, dithered_image_, dp_, dp_.stability);

        watermark(dithered_image, dp_.watermark);

        //  The new dithered grayscale is the previous one
        dithered_image_ = dithered_image;
    }

    //  The current dithered image
    [[nodiscard]] grayscale current() const
    {
        return dithered_image_;
    }
};

} // namespace macflim
