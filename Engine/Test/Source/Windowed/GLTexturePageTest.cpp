// The one-layer page, on the backend that has to accept it: GL fixes the texture target at creation,
// so an image created as GL_TEXTURE_2D can never be sampled by a sampler2DArray. `arrayLayers > 1`
// already chose the array target; this suite pins the one-layer case and the guard that refuses an
// array view over plain 2D storage.

#include "RHI/Core/ImageResource.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Core/TextureCreateInfo.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#if YA_HAVE_GL_BACKEND
    #include "OpenGLImage.h"
    #include "glad/glad.h"
    #include "GLTestSupport.h"

namespace ya
{
namespace
{

constexpr uint32_t kPageSize = 8;

bool createGLWindow(SDLNativeWindow& window)
{
    if (!window.init()) {
        return false;
    }
    return window.recreate(WindowCreateInfo{
        .renderAPI = ERenderAPI::OpenGL,
        .title     = "GLTexturePageTest",
        .width     = 64,
        .height    = 64,
    });
}

std::vector<unsigned char> readLayerZero(const IImage& image)
{
    const auto*                glImage = static_cast<const OpenGLImage*>(&image);
    std::vector<unsigned char> pixels(static_cast<std::size_t>(image.getWidth()) * image.getHeight() * 4, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(glImage->glTarget(), glImage->glHandle());
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(glImage->glTarget(), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    return pixels;
}

class GLTexturePageTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        ASSERT_TRUE(createGLWindow(_window));

        RenderCreateInfo ci;
        ci.renderAPI = ERenderAPI::OpenGL;
        ci.startupSurfaces.push_back(StartupSurfaceDesc{
            .surface     = &_window,
            .swapchainCI = SwapchainCreateInfo{.bVsync = false},
        });
        _render.reset(IRender::create(ci));
        ASSERT_NE(_render, nullptr);
        ASSERT_TRUE(_render->init(ci));
        ASSERT_TRUE(ya::test::loadGLEntryPoints());
    }

    void TearDown() override
    {
        if (_render != nullptr) {
            _render->destroy();
            _render.reset();
        }
        _window.destroy();
    }

    std::unique_ptr<IRender> _render;
    SDLNativeWindow          _window;
};

} // namespace

TEST_F(GLTexturePageTest, OneLayerPageAllocatesArrayStorageAndTakesItsPixels)
{
    const auto page = createImageResource(*_render, ImageResourceCreateInfo{
                                                        .label          = "GLTexturePage.OneLayer",
                                                        .width          = kPageSize,
                                                        .height         = kPageSize,
                                                        .usage          = static_cast<EImageUsage::T>(
                                                            EImageUsage::Sampled | EImageUsage::TransferDst),
                                                        .layerCount     = 1,
                                                        .isArrayTexture = true,
                                                    });
    ASSERT_NE(page, nullptr);
    ASSERT_TRUE(page->isValid());

    const auto* glImage = static_cast<const OpenGLImage*>(page->getImage());
    ASSERT_NE(glImage, nullptr);
    EXPECT_EQ(glImage->glTarget(), static_cast<GLenum>(GL_TEXTURE_2D_ARRAY))
        << "a one-layer page is still an array; a sampler2DArray cannot sample GL_TEXTURE_2D";
    EXPECT_EQ(page->getDesc().defaultView.viewType, EImageViewType::View2DArray);

    std::vector<unsigned char> pixels(static_cast<std::size_t>(kPageSize) * kPageSize * 4);
    for (uint32_t i = 0; i < kPageSize * kPageSize; ++i) {
        pixels[i * 4 + 0] = static_cast<unsigned char>(i & 0xFF);
        pixels[i * 4 + 1] = 0x40;
        pixels[i * 4 + 2] = 0x80;
        pixels[i * 4 + 3] = 0xFF;
    }
    ASSERT_TRUE(writeImageRegion(*_render, *page, 0, 0, kPageSize, kPageSize, pixels.data()));
    EXPECT_EQ(readLayerZero(*page->getImage()), pixels);
}

TEST_F(GLTexturePageTest, APlainTwoDImageRefusesAnArrayView)
{
    const auto plain = createImageResource(*_render, ImageResourceCreateInfo{
                                                         .label      = "GLTexturePage.Plain2D",
                                                         .width      = kPageSize,
                                                         .height     = kPageSize,
                                                         .usage      = static_cast<EImageUsage::T>(
                                                             EImageUsage::Sampled | EImageUsage::TransferDst),
                                                         .layerCount = 1,
                                                     });
    ASSERT_NE(plain, nullptr);

    const auto view = _render->getResourceFactory()->createImageView(
        plain->getImageShared(),
        ImageViewCreateInfo{
            .label       = "GLTexturePage.BadArrayView",
            .viewType    = EImageViewType::View2DArray,
            .aspectFlags = EImageAspect::Color,
            .levelCount  = 1,
            .layerCount  = 1,
        });
    EXPECT_EQ(view, nullptr)
        << "an array view over a plain 2D texture would sample through a mismatched GL target";
}

} // namespace ya

#endif // YA_HAVE_GL_BACKEND
