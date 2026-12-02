#pragma once

#include "RHI/Core/DescriptorSet.h"

#include "glad/glad.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ya
{

struct GLRender;
struct GLGraphicsPipeline;
struct YA_RHI_BACKEND_API GLDescriptorHelper;

/// The RHI's descriptor-set declaration, kept as data.
///
/// GL has no descriptor set layout object: the bindings become the binding POINTS and
/// texture UNITS the pipeline assigns when it links a program, so a layout only has to
/// remember what was declared. The names in it are the join -- see
/// DescriptorSetLayoutBinding::name.
struct YA_RHI_BACKEND_API GLDescriptorSetLayout final : public IDescriptorSetLayout
{
  public:
    explicit GLDescriptorSetLayout(DescriptorSetLayoutDesc layout) : _layout(std::move(layout)) {}

    [[nodiscard]] const DescriptorSetLayoutDesc& getLayoutInfo() const override { return _layout; }
    [[nodiscard]] void*                          getHandle() const override { return const_cast<GLDescriptorSetLayout*>(this); }

  private:
    DescriptorSetLayoutDesc _layout;
};

/// GL has neither a descriptor pool nor a descriptor set object: a set is an identity
/// whose contents live in the device's helper (there is one context, so one table).
/// The pool hands those identities out and forgets them on reset. A token is allocated
/// as a stable address so a handle can never be confused with a reused one.
struct YA_RHI_BACKEND_API GLDescriptorPool final : public IDescriptorPool
{
  public:
    explicit GLDescriptorPool(GLRender& render);
    ~GLDescriptorPool() override;

    bool                allocateDescriptorSets(const std::shared_ptr<IDescriptorSetLayout>& layout, uint32_t count,
                                               std::vector<DescriptorSetHandle>& outSets) override;
    DescriptorSetHandle allocateDescriptorSets(const std::shared_ptr<IDescriptorSetLayout>& layout) override;
    void                resetPool() override;
    void                setDebugName(const char* name) override { (void)name; }
    void*               getHandle() const override { return const_cast<GLDescriptorPool*>(this); }

  private:
    /// The device's table, or null when the device is already gone. A pool that outlives its
    /// device is a caller error, but forgetting a set in a table that no longer exists is not
    /// something to crash on: there is nothing left to forget.
    [[nodiscard]] GLDescriptorHelper* helper() const;

    GLRender&                               _render;
    std::vector<std::unique_ptr<uint8_t[]>> _tokens;
};

/// The device's descriptor data, and the one place a descriptor set becomes GL state.
///
/// The pipeline owns the mapping (set, binding) -> (uniform block point | texture unit);
/// this resolves the descriptor data and installs it there. Nothing here guesses at an
/// index: a binding the pipeline did not declare, or a descriptor that was never
/// written, is a named refusal and the draw keeps its previous GL binding.
struct YA_RHI_BACKEND_API GLDescriptorHelper final : public IDescriptorSetHelper
{
  public:
    explicit GLDescriptorHelper(GLRender& render) : _render(render) {}

    void updateDescriptorSets(const std::vector<WriteDescriptorSet>& writes,
                              const std::vector<CopyDescriptorSet>&  copies) override;

    /// Records what \p set was allocated against. The pool calls this per allocation so a
    /// write is checked against the declaration at write time instead of guessed at bind
    /// time.
    void registerDescriptorSet(DescriptorSetHandle set, const DescriptorSetLayoutDesc& layout);

    /// Drops every binding of \p set. The pool's reset calls this: a set token that is
    /// about to be reused must not answer with the previous owner's descriptors.
    void forgetDescriptorSet(DescriptorSetHandle set);

    /// Installs every binding \p pipeline declares, reading each one from \p sets (indexed
    /// by set number). \p sets comes from the sink's bind state, so a set bound earlier
    /// is still installed -- GL's bindings are context state, not per-draw.
    bool bindDescriptorSets(const GLGraphicsPipeline& pipeline, const std::vector<DescriptorSetHandle>& sets);

  private:
    struct FElement
    {
        EPipelineDescriptorType::T type     = EPipelineDescriptorType::UniformBuffer;
        bool                       bWritten = false;
        // Uniform buffer descriptor, as the GL names it is bound with.
        GLuint   buffer = 0;
        uint64_t offset = 0;
        uint64_t range  = 0;
        // Sampled image descriptor, resolved to the GL names at write time.
        GLuint      texture = 0;
        GLenum      target  = GL_TEXTURE_2D;
        GLuint      sampler = 0;
        std::string label;
    };
    struct FSet
    {
        DescriptorSetLayoutDesc                             layout;
        std::unordered_map<uint32_t, std::vector<FElement>> bindings;
    };

    const FElement* resolve(const std::vector<DescriptorSetHandle>& sets, uint32_t set, uint32_t binding,
                            uint32_t element) const;
    bool            reportBindingError(const char* what, uint32_t set, uint32_t binding, uint32_t element) const;

    GLRender&                       _render;
    std::unordered_map<void*, FSet> _sets;
};

} // namespace ya
