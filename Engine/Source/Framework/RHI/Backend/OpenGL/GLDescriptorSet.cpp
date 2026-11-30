#include "GLDescriptorSet.h"

#include "GLErrorCheckpoint.h"

#include "GLPipeline.h"
#include "GLRender.h"
#include "OpenGLImage.h"
#include "OpenGLRenderResourceFactory.h"

#include "Core/Log.h"

#include <algorithm>
#include <format>

namespace ya
{

namespace
{

/// The GL name a resource handle carries. GL handles ARE the names (see
/// OpenGLImage::getHandle), so a descriptor write already holds what the bind call
/// needs and nothing has to be looked up again.
GLuint nameOf(ImageViewHandle handle)
{
    return static_cast<GLuint>(reinterpret_cast<uintptr_t>(handle.ptr));
}

GLuint nameOf(BufferHandle handle)
{
    return static_cast<GLuint>(reinterpret_cast<uintptr_t>(handle.ptr));
}

GLuint nameOf(SamplerHandle handle)
{
    return static_cast<GLuint>(reinterpret_cast<uintptr_t>(handle.ptr));
}

/// A view handle is the view object's address (see OpenGLImageView::getHandle): GL has
/// no view object, so the wrapper plus its range IS the view. The cast therefore only
/// answers nullptr for a handle that is not this backend's view at all, which is what a
/// descriptor written against another backend's view looks like.
const OpenGLImageView* viewOf(ImageViewHandle handle)
{
    if (handle.ptr == nullptr) {
        return nullptr;
    }
    auto* view = static_cast<IImageView*>(handle.ptr);
    return dynamic_cast<const OpenGLImageView*>(view);
}

} // namespace

GLDescriptorPool::GLDescriptorPool(GLRender& render) : _render(render) {}

GLDescriptorPool::~GLDescriptorPool()
{
    resetPool();
}

GLDescriptorHelper* GLDescriptorPool::helper() const
{
    return dynamic_cast<GLDescriptorHelper*>(_render.getDescriptorHelper());
}

bool GLDescriptorPool::allocateDescriptorSets(const std::shared_ptr<IDescriptorSetLayout>& layout, uint32_t count,
                                              std::vector<DescriptorSetHandle>&          outSets)
{
    if (layout == nullptr) {
        YA_CORE_ERROR("GLDescriptorPool::allocateDescriptorSets: layout is null");
        return false;
    }
    GLDescriptorHelper* table = helper();
    if (table == nullptr) {
        YA_CORE_ERROR("GLDescriptorPool::allocateDescriptorSets: the device has no descriptor table (never "
                      "initialized, or already destroyed)");
        return false;
    }
    outSets.clear();
    outSets.reserve(count);
    for (uint32_t index = 0; index < count; ++index) {
        // A heap allocation, not a reused slot: a stale handle must stay distinguishable
        // from a live one for as long as anyone holds it.
        auto token = std::make_unique<uint8_t[]>(sizeof(uint8_t));
        auto* raw  = token.get();
        _tokens.push_back(std::move(token));
        table->registerDescriptorSet(DescriptorSetHandle(raw), layout->getLayoutInfo());
        outSets.push_back(DescriptorSetHandle(raw));
    }
    return true;
}

DescriptorSetHandle GLDescriptorPool::allocateDescriptorSets(const std::shared_ptr<IDescriptorSetLayout>& layout)
{
    std::vector<DescriptorSetHandle> sets;
    if (!allocateDescriptorSets(layout, 1, sets)) {
        return DescriptorSetHandle{};
    }
    return sets.front();
}

void GLDescriptorPool::resetPool()
{
    if (GLDescriptorHelper* table = helper(); table != nullptr) {
        for (const std::unique_ptr<uint8_t[]>& token : _tokens) {
            table->forgetDescriptorSet(DescriptorSetHandle(token.get()));
        }
    }
    _tokens.clear();
}

void GLDescriptorHelper::registerDescriptorSet(DescriptorSetHandle set, const DescriptorSetLayoutDesc& layout)
{
    FSet& data   = _sets[set.ptr];
    data.layout  = layout;
    data.bindings.clear();
}

void GLDescriptorHelper::forgetDescriptorSet(DescriptorSetHandle set)
{
    _sets.erase(set.ptr);
}

void GLDescriptorHelper::updateDescriptorSets(const std::vector<WriteDescriptorSet>& writes,
                                              const std::vector<CopyDescriptorSet>&  copies)
{
    auto elementsOf = [this](DescriptorSetHandle set, uint32_t binding, uint32_t count) -> std::vector<FElement>* {
        auto setIt = _sets.find(set.ptr);
        if (setIt == _sets.end()) {
            YA_CORE_ERROR("GLDescriptorHelper::updateDescriptorSets: set {} was never allocated by this device",
                          static_cast<const void*>(set.ptr));
            return nullptr;
        }
        FSet& data = setIt->second;
        const auto declared = std::ranges::find_if(data.layout.bindings, [binding](const DescriptorSetLayoutBinding& b) {
            return b.binding == binding;
        });
        if (declared == data.layout.bindings.end()) {
            YA_CORE_ERROR("GLDescriptorHelper::updateDescriptorSets: set '{}' declares no binding {}",
                          data.layout.label,
                          binding);
            return nullptr;
        }
        if (declared->descriptorCount == 0 || count > declared->descriptorCount) {
            YA_CORE_ERROR("GLDescriptorHelper::updateDescriptorSets: set '{}' binding {} writes {} of {} descriptors",
                          data.layout.label,
                          binding,
                          count,
                          declared->descriptorCount);
            return nullptr;
        }
        std::vector<FElement>& elements = data.bindings[binding];
        elements.resize(declared->descriptorCount);
        for (FElement& element : elements) {
            element.type = declared->descriptorType;
        }
        return &elements;
    };

    for (const WriteDescriptorSet& write : writes) {
        const uint32_t count = write.descriptorCount != 0
                                   ? write.descriptorCount
                                   : static_cast<uint32_t>(std::max(write.bufferInfos.size(), write.imageInfos.size()));
        std::vector<FElement>* elements = elementsOf(write.dstSet, write.dstBinding, write.dstArrayElement + count);
        if (elements == nullptr) {
            continue;
        }
        for (uint32_t index = 0; index < count; ++index) {
            const uint32_t slot = write.dstArrayElement + index;
            if (slot >= elements->size()) {
                YA_CORE_ERROR("GLDescriptorHelper::updateDescriptorSets: element {} is outside binding {}",
                              slot,
                              write.dstBinding);
                break;
            }
            FElement& element = (*elements)[slot];
            switch (write.descriptorType) {
            case EPipelineDescriptorType::UniformBuffer:
            {
                if (index >= write.bufferInfos.size()) {
                    YA_CORE_ERROR("GLDescriptorHelper::updateDescriptorSets: binding {} has fewer buffer infos than descriptors",
                                  write.dstBinding);
                    break;
                }
                const DescriptorBufferInfo& info = write.bufferInfos[index];
                element.buffer                   = nameOf(info.buffer);
                element.offset                   = info.offset;
                element.range                    = info.range;
                element.bWritten                 = element.buffer != 0;
                element.label                    = std::format("buffer {}", element.buffer);
                break;
            }
            case EPipelineDescriptorType::CombinedImageSampler:
            case EPipelineDescriptorType::SampledImage:
            {
                if (index >= write.imageInfos.size()) {
                    YA_CORE_ERROR("GLDescriptorHelper::updateDescriptorSets: binding {} has fewer image infos than descriptors",
                                  write.dstBinding);
                    break;
                }
                const DescriptorImageInfo& info = write.imageInfos[index];
                const OpenGLImageView*     view = viewOf(info.imageView);
                if (view == nullptr || view->image() == nullptr) {
                    YA_CORE_ERROR("GLDescriptorHelper::updateDescriptorSets: binding {} element {} is not a GL image view",
                                  write.dstBinding,
                                  slot);
                    break;
                }
                element.texture  = view->image()->glHandle();
                element.target   = view->image()->glTarget();
                element.sampler  = nameOf(info.sampler);
                element.bWritten = element.texture != 0;
                element.label    = view->image()->label();
                break;
            }
            default:
                // The pipeline refuses these at creation; a write that reached here is a
                // caller that skipped the pipeline, and guessing a GL mapping for it would
                // be the silent substitution this backend does not do.
                YA_CORE_ERROR("GLDescriptorHelper::updateDescriptorSets: descriptor type {} has no GL mapping",
                              static_cast<int>(write.descriptorType));
                break;
            }
        }
    }

    for (const CopyDescriptorSet& copy : copies) {
        std::vector<FElement>* source = elementsOf(copy.srcSet, copy.srcBinding, copy.srcArrayElement + copy.descriptorCount);
        std::vector<FElement>* target = elementsOf(copy.dstSet, copy.dstBinding, copy.dstArrayElement + copy.descriptorCount);
        if (source == nullptr || target == nullptr) {
            continue;
        }
        for (uint32_t index = 0; index < copy.descriptorCount; ++index) {
            const uint32_t srcSlot = copy.srcArrayElement + index;
            const uint32_t dstSlot = copy.dstArrayElement + index;
            if (srcSlot >= source->size() || dstSlot >= target->size()) {
                YA_CORE_ERROR("GLDescriptorHelper::updateDescriptorSets: copy of element {} -> {} is outside its binding",
                              srcSlot,
                              dstSlot);
                break;
            }
            (*target)[dstSlot] = (*source)[srcSlot];
        }
    }
}

const GLDescriptorHelper::FElement* GLDescriptorHelper::resolve(const std::vector<DescriptorSetHandle>& sets, uint32_t set,
                                                                uint32_t binding, uint32_t element) const
{
    if (set >= sets.size() || sets[set].ptr == nullptr) {
        return nullptr;
    }
    auto setIt = _sets.find(sets[set].ptr);
    if (setIt == _sets.end()) {
        return nullptr;
    }
    auto bindingIt = setIt->second.bindings.find(binding);
    if (bindingIt == setIt->second.bindings.end() || element >= bindingIt->second.size()) {
        return nullptr;
    }
    return &bindingIt->second[element];
}

bool GLDescriptorHelper::reportBindingError(const char* what, uint32_t set, uint32_t binding, uint32_t element) const
{
    YA_CORE_ERROR("GLDescriptorHelper::bindDescriptorSets: {} descriptor for set {} binding {} element {} is not "
                  "written -- the draw keeps its previous GL binding",
                  what,
                  set,
                  binding,
                  element);
    return false;
}

bool GLDescriptorHelper::bindDescriptorSets(const GLGraphicsPipeline& pipeline,
                                            const std::vector<DescriptorSetHandle>& sets)
{
    if (pipeline.program() == 0) {
        // No program is the state the previous bind left; there is nothing to address.
        return false;
    }

    GLint maxBlocks = 0;
    GLint maxUnits  = 0;
    glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS, &maxBlocks);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &maxUnits);

    bool bound = true;
    for (const GLBufferBinding& binding : pipeline.bufferBindings()) {
        for (uint32_t element = 0; element < binding.count; ++element) {
            const FElement* descriptor = resolve(sets, binding.set, binding.binding, element);
            if (descriptor == nullptr || !descriptor->bWritten) {
                bound = reportBindingError("uniform buffer", binding.set, binding.binding, element);
                continue;
            }
            const GLuint point = binding.point + element;
            if (point >= static_cast<GLuint>(maxBlocks)) {
                YA_CORE_ERROR("GLDescriptorHelper::bindDescriptorSets: uniform block point {} exceeds the device's {}",
                              point,
                              maxBlocks);
                bound = false;
                continue;
            }
            glBindBufferRange(GL_UNIFORM_BUFFER, point, descriptor->buffer,
                              static_cast<GLintptr>(descriptor->offset),
                              static_cast<GLsizeiptr>(descriptor->range));
            YA_GL_PROBE("GLDescriptorSet.bindUniformRange");
        }
    }

    GLint previousUnit = GL_TEXTURE0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousUnit);
    for (const GLTextureBinding& binding : pipeline.textureBindings()) {
        for (uint32_t element = 0; element < binding.count; ++element) {
            const FElement* descriptor = resolve(sets, binding.set, binding.binding, element);
            if (descriptor == nullptr || !descriptor->bWritten) {
                bound = reportBindingError("sampled image", binding.set, binding.binding, element);
                continue;
            }
            const GLuint unit = binding.unit + element;
            if (unit >= static_cast<GLuint>(maxUnits)) {
                YA_CORE_ERROR("GLDescriptorHelper::bindDescriptorSets: texture unit {} exceeds the device's {}", unit,
                              maxUnits);
                bound = false;
                continue;
            }
            glActiveTexture(GL_TEXTURE0 + unit);
            glBindTexture(descriptor->target, descriptor->texture);
            glBindSampler(unit, descriptor->sampler);
        }
    }
    glActiveTexture(static_cast<GLenum>(previousUnit));
    YA_GL_PROBE("GLDescriptorSet.bind");
    return bound;
}

} // namespace ya
