
#include "stdafx.h"

#define STB_IMAGE_IMPLEMENTATION

#include "renderer.h"
#include <cmath>
#include "UI/displayscale.h"

#include "ECS/entitysystem.h"

#include <filesystem>
namespace fs = std::filesystem;

#include "logger.h"

#include "Helpers/openglobject.h"

// stb_image.h comes in with renderer.h, after the define above
#include "Loaders/gridatlasloader.h"

#include "Memory/concurrentqueue.h"

#include "UI/uisystem.h"

#include "2D/position.h"

namespace pg
{
    namespace
    {
        constexpr static const char * const DOM = "Renderer";
    }

    void RenderCall::log() const
    {
        LOG_INFO("RenderCall", "Key: " << key);
        LOG_INFO("RenderCall", "Visible : " << getVisibility() << ", depth: " << getDepth() << ", mat: " << getMaterialId());
        LOG_INFO("RenderCall", "Data size: " << data.size());

        std::string dataString;
        for (const auto value : data)
        {
            dataString += std::to_string(value) + ", ";
        }

        LOG_INFO("RenderCall", "Data values: " << dataString);
    }

    // void RenderCall::processUiComponent(UiComponent *component)
    // {
    //     setVisibility(component->isVisible());

    //     if (not component->isWindowClipped())
    //     {
    //         state.scissorEnabled = true;
    //         float tx = component->clipTopLeft.horizontalAnchor;
    //         float ty = component->clipTopLeft.verticalAnchor;

    //         float bx = component->clipBottomRight.horizontalAnchor;
    //         float by = component->clipBottomRight.verticalAnchor;

    //         // To get width and height you need to subtract bottom corner to the top corner
    //         state.scissorBound = constant::Vector4D{tx, ty, bx - tx, by - ty};
    //     }

    //     setDepth(component->pos.z);
    // }

    void RenderCall::processPositionComponent(CompRef<PositionComponent> component)
    {
        setVisibility(component->isRenderable());

        auto entity = component.getEntity();

        if (entity and entity->has<ClippedTo>())
        {
            auto clippedTo = entity->get<ClippedTo>();

            // Intersect every clipper up the chain. An empty intersection is a valid,
            // zero-sized scissor: a row scrolled out of a nested list draws nothing.
            bool found = false;
            const auto rect = effectiveClipRect(component.ecsRef, clippedTo->clipperId, found);

            if (found)
            {
                state.scissorEnabled = true;
                state.scissorBound = rect;
            }
        }

        setDepth(component->z);
    }

    BaseAbstractRenderer::BaseAbstractRenderer(MasterRenderer *masterRenderer, const RenderStage& stage) : masterRenderer(masterRenderer), renderStage(stage)
    {
        LOG_THIS_MEMBER("Base Abstract Renderer");

        masterRenderer->addRenderer(this);
    }

    struct MasterRenderer::TextureRegisteringQueue
    {
        moodycamel::ConcurrentQueue<TextureRegisteringQueueItem> queue;
    };

    MasterRenderer::MasterRenderer(const std::string& noneTexturePath) : textureRegisteringQueue(std::make_unique<TextureRegisteringQueue>())
    {
        LOG_THIS_MEMBER(DOM);

        if (noneTexturePath != "")
        {
            registerTexture("NoneIcon", noneTexturePath.c_str());
        }

        initializeParameters();
    }

    MasterRenderer::~MasterRenderer()
    {
        LOG_THIS_MEMBER(DOM);
    }

    bool MasterRenderer::canUploadNow() const
    {
        return ecsRef and not ecsRef->isRunning();
    }

    void MasterRenderer::queueRegisterTexture(const std::string& name, const std::function<OpenGLTexture(size_t)>& callback)
    {
        // A standalone renderer (no ECS, as in headless tests) has no GL context and
        // no render pass to run the callback, so defer instead of dereferencing ecsRef
        // or uploading immediately. Real setup (attached, not yet running) still uploads.
        if (not ecsRef or ecsRef->isRunning())
            textureRegisteringQueue->queue.enqueue(TextureRegisteringQueueItem{name, callback});
        else
            registerTexture(name, callback);
    }

    void MasterRenderer::processCameraRegister()
    {
        for (auto id : cameraRegisterQueue)
        {
            auto camera = ecsRef->getComponent<BaseCamera2D>(id);

            if (not camera)
            {
                LOG_MILE("Renderer", "Camera " << id << " not found");
                continue;
            }

            cameraList.push_back(camera);
            ++nbCamera;
        }

        cameraRegisterQueue.clear();
    }

    void MasterRenderer::onEvent(const OnSDLScanCode&)
    {
        // Todo
        // switch (event.key)
        // {
        // case SDL_Scancode::SDL_SCANCODE_I:
        //     camera.processCameraMovement(constant::Camera_Movement::FORWARD, 0.1);
        //     break;

        // case SDL_Scancode::SDL_SCANCODE_J:
        //     camera.processCameraMovement(constant::Camera_Movement::LEFT, 0.1);
        //     break;

        // case SDL_Scancode::SDL_SCANCODE_L:
        //     camera.processCameraMovement(constant::Camera_Movement::RIGHT, 0.1);
        //     break;

        // case SDL_Scancode::SDL_SCANCODE_K:
        //     camera.processCameraMovement(constant::Camera_Movement::BACKWARD, 0.1);
        //     break;


        // default:
        //     break;
        // }
    }

    void MasterRenderer::execute()
    {
        // LOG_INFO(DOM, "=== MasterRenderer::execute() START === Frame: " << nbGeneratedFrames);

        // Todo Fix in group and ecs ! ( whereaver we are holding pointer of a comp actually ! )
        // Todo hold a ref to the component list and the component index inside of this list instead of the raw pointer to not get invalidated on resize !

        // inSwap = true;

        // {
        //     std::unique_lock lk(renderMutex);
        //     execCv.notify_all();

        //     renderCv.wait(lk, [this]{ return inBetweenRender.load();});
        // }

        // for (auto renderer : renderers)
        // {
        //     renderer->updateMeshes();
        // }

        if (inSwap)
        {
            needNewRender = true;
            return;
        }

        if (newMaterialRegistered)
        {
            return;
        }

        if (materialRegisterQueue.size() > 0)
        {
            LOG_MILE(DOM, "  Processing " << materialRegisterQueue.size() << " materials in queue");
            materialListTemp.clear();
            materialDictTemp.clear();

            materialListTemp = materialList;
            materialDictTemp = materialDict;

            for (const auto& holder : materialRegisterQueue)
            {
                LOG_MILE(DOM, "    Registering material: " << holder.materialName);
                materialListTemp.push_back(holder.material);

                if (holder.materialName != "")
                    materialDictTemp[holder.materialName] = nbMaterials;

                nbMaterials++;
            }

            newMaterialRegistered = true;

            materialRegisterQueue.clear();

            needNewRender = true;

            return;
        }

        if (cameraRegisterQueue.size() > 0)
        {
            processCameraRegister();
        }

        // If the skip flag is set we unset it and we pass the current render update
        if (skipRenderPass > 0)
        {
            skipRenderPass--;
            return;
        }

        auto tempRenderList = currentRenderList == 0 ? 1 : 0;

        // auto start = std::chrono::steady_clock::now();

        renderCallList[tempRenderList].clear();

        bool isDirty = false;

        for (auto renderer : renderers)
        {
            isDirty |= renderer->isDirty();

            renderer->setDirty(false);
        }

        // bool isCameraDirty = false;

        // for (auto* camera : cameraList)
        // {
        //     if (camera->dirty)
        //     {
        //         isCameraDirty = true;
        //         camera->constructMatrices();
        //     }
        // }

        // Todo not fully functional yet
        // isDirty |= isCameraDirty;

        // if (isCameraDirty)
        // {
        //     for (auto renderer : renderers)
        //     {
        //         renderer->setDirty(true);
        //     }
        // }

        // Nothing changed since last time we can skip the render pass
        if (not isDirty)
        {
            needNewRender = true;
            return;
        }

        std::map<uint64_t, std::vector<RenderCall>> buckets;

        for (auto renderer : renderers)
        {
            const auto& calls = renderer->getRenderCalls();

            for (const auto& rc : calls)
            {
                auto& group = buckets[rc.key];
                bool found = false;

                for (auto& call : group)
                {
                    if (call.batchable and rc.batchable and call.state == rc.state)
                    {
                        call.data.insert(call.data.end(), rc.data.begin(), rc.data.end());
                        found = true;
                        break;
                    }
                }

                // The renderer keeps its call list between frames so this has to be a copy
                if (not found)
                    group.push_back(rc);
            }
        }

        std::vector<RenderCall> merged;
        // The list being rendered is the best estimate of this frame's call count
        merged.reserve(renderCallList[currentRenderList].size());

        for (auto& pair : buckets)
        {
            // After this point all the render calls are invisible so we don't need to process them
            if (pair.first > (static_cast<uint64_t>(1) << 63))
            {
                break;
            }

            // Pre process the render calls before passing them to the render stage
            for (auto& call : pair.second)
            {
                auto materialId = call.getMaterialId();

                if (materialId >= materialList.size())
                {
                    LOG_ERROR(DOM, "Unknown material id: " << materialId);
                    continue;
                }

                const auto& material = getMaterial(materialId);

                // If the mesh is not set we use the one from the material
                if (not call.mesh)
                {
                    call.mesh = material.mesh;
                }

                // We get the number of elements to render
                if (material.nbAttributes == 0)
                {
                    call.nbElements = 1;
                }
                else
                {
                    call.nbElements = call.data.size() / material.nbAttributes;

                    if (call.nbElements == 0)
                    {
                        LOG_ERROR(DOM, "No elements in the render call should be impossible !");
                        continue;
                    }
                }

                merged.emplace_back(std::move(call));
            }
        }

        renderCallList[tempRenderList].swap(merged);

        nbGeneratedFrames++;

        if (reRenderAll)
        {
            for (auto r : renderers)
            {
                r->changed = true;
                r->setDirty(true);
            }

            LOG_INFO(DOM, "Re-rendering all the renderers");
            reRenderAll = false;
        }

        inSwap = true;

        needNewRender = true;
    }

    void MasterRenderer::registerTexture(const std::string& name, const std::function<OpenGLTexture(size_t)>& callback)
    {
        const auto& it = textureList.find(name);

        size_t oldId = 0;

        if (it == textureList.end())
        {
            LOG_MILE(DOM, "Registering texture: " << name);
        }
        else
        {
            LOG_WARNING(DOM, "Replacing registered texture: " << name);
            oldId = it->second.id;
        }

        auto texture = callback(oldId);

        if (texture.id != 0)
        {
            registerTexture(name, texture);
        }
        else
        {
            LOG_ERROR(DOM, "Trying to register a null texture: " << name);
        }
    }

    CaptureSize MasterRenderer::captureSize(int windowWidth, int windowHeight, int drawnWidth, int drawnHeight)
    {
        if (drawnWidth > 0 and drawnHeight > 0)
            return CaptureSize{ drawnWidth, drawnHeight };

        return CaptureSize{ windowWidth, windowHeight };
    }

    CaptureSize MasterRenderer::captureSize() const
    {
        const int screenWidth = systemParameters.at("ScreenWidth").get<int>();
        const int screenHeight = systemParameters.at("ScreenHeight").get<int>();

        // The window drawn on is the one whose context is current; none in a headless test
        int drawnWidth = 0;
        int drawnHeight = 0;

        if (auto window = SDL_GL_GetCurrentWindow())
            SDL_GL_GetDrawableSize(window, &drawnWidth, &drawnHeight);

        return captureSize(screenWidth, screenHeight, drawnWidth, drawnHeight);
    }

    void MasterRenderer::getFrameData()
    {
        // The frame is drawn on the drawable's pixels (Window::resize sets the viewport to them): on a
        // dense screen more than the window's units, the same number on any other
        const auto size = captureSize();

        std::vector<unsigned char> pixels(static_cast<size_t>(size.width) * size.height * 4); // RGBA format

        glReadPixels(0, 0, size.width, size.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

        ecsRef->sendEvent(SavedFrameData{ std::move(pixels), size.width, size.height });
    }

    void MasterRenderer::processTextureRegister()
    {
        TextureRegisteringQueueItem item;

        bool found = textureRegisteringQueue->queue.try_dequeue(item);

        while (found)
        {
            registerTexture(item.name, item.callback);

            found = textureRegisteringQueue->queue.try_dequeue(item);
        }
    }

    void MasterRenderer::renderAll()
    {
        // Todo Clear screen here

        processTextureRegister();

        for (auto camera : cameraList)
        {
            if (camera->dirty)
            {
                // isCameraDirty = true;
                camera->constructMatrices();
            }
        }

        const auto& rTable = getParameter();
        const int screenWidth = rTable.at("ScreenWidth").get<int>();
        const int screenHeight = rTable.at("ScreenHeight").get<int>();

        for (const auto& call : renderCallList[currentRenderList])
        {
            processRenderCall(call, rTable, screenWidth, screenHeight);
        }

        if (saveCurrentFrame)
        {
            getFrameData();

            saveCurrentFrame = false;
        }

        nbRenderedFrames++;
    }

    void MasterRenderer::endRender()
    {
        bool materialsWereSwapped = false;

        if (inSwap)
        {
            currentRenderList ^= 1;

            inSwap = false;

            nbShownFrames++;
        }

        if (newMaterialRegistered)
        {
            std::swap(materialListTemp, materialList);
            std::swap(materialDictTemp, materialDict);

            newMaterialRegistered = false;
            materialsWereSwapped = true;

            // CRITICAL FIX: Mark all renderers as dirty when materials are swapped
            // This ensures that execute() will rebuild render calls with the new materials
            for (auto renderer : renderers)
            {
                renderer->setDirty(true);
            }
        }

        // If materials were just swapped, keep needNewRender true to force a rebuild
        // Otherwise, clear it since this frame has been rendered
        if (not materialsWereSwapped)
        {
            needNewRender = false;
        }
    }

    void MasterRenderer::registerShader(const std::string& name, OpenGLShaderProgram *shaderProgram)
    {
        LOG_THIS_MEMBER(DOM);

        shaderList[name] = shaderProgram;
    }

    void MasterRenderer::registerShader(const std::string& name, const std::string& vsPath, const std::string& fsPath)
    {
        LOG_THIS_MEMBER(DOM);

        auto shaderProgram = new OpenGLShaderProgram(vsPath, fsPath);

        registerShader(name, shaderProgram);
    }

    std::optional<DecodedImage> decodeImageFile(const std::string& path)
    {
        // The bytes come through the file layer (the APK on Android) and are freed once decoded
        auto bytes = UniversalFileAccessor::readBytes(path);

        if (not bytes)
        {
            LOG_ERROR(DOM, "Failed to load texture: " << path << ", cannot read the file");
            return std::nullopt;
        }

        DecodedImage image;

        image.pixels.reset(stbi_load_from_memory(reinterpret_cast<const unsigned char*>(bytes->data()), static_cast<int>(bytes->size()), &image.width, &image.height, &image.channels, STBI_rgb_alpha));

        if (not image.pixels)
        {
            if (stbi_failure_reason())
            {
                LOG_ERROR(DOM, "Failed to load texture: " << path << ", error: " << stbi_failure_reason());
            }
            else
            {
                LOG_ERROR(DOM, "Failed to load texture: Unknown");
            }

            return std::nullopt;
        }

        return image;
    }

    // TODO mirror or not the texture
    // Todo add an argument to specify the type of texture loaded, e.g.: RGBA, RGB, ...
    OpenGLTexture MasterRenderer::registerTextureHelper(const std::string& name, const char* texturePath, size_t oldId, bool instantRegister)
    {
        LOG_THIS_MEMBER(DOM);

        auto image = decodeImageFile(texturePath);

        if (not image)
            return OpenGLTexture{};

        const int width = image->width;
        const int height = image->height;
        const int nrChannels = image->channels;
        const unsigned char* data = image->pixels.get();

        LOG_INFO(DOM, "Loaded texture " << name << " from " << texturePath << " with width = " << width << " height = " << height << " nbchannels = " << nrChannels);

        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

        unsigned int texture;

        if (oldId)
        {
            texture = oldId;
            glBindTexture(GL_TEXTURE_2D, texture);
        }
        else
        {
            glGenTextures(1, &texture);
        }

        glBindTexture(GL_TEXTURE_2D, texture);
        // set the texture wrapping parameters
        //glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        //glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
#ifdef __EMSCRIPTEN__
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
//         glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
//         glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
#else
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        // set texture filtering parameters
#endif
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        // load image, create texture and generate mipmaps
        OpenGLTexture tex;

        tex.id = texture;

        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
        tex.transparent = true;

        // Todo this doesn't work properly with fully solid textures
        // if (nrChannels == 4)
        // {
        //     glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
        //     tex.transparent = true;
        // }
        // else
        // {
        //     glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, width, height, 0, GL_RGB, GL_UNSIGNED_BYTE, data);
        //     tex.transparent = false;
        // }

        glGenerateMipmap(GL_TEXTURE_2D);

        if (instantRegister)
            registerTexture(name, tex);

        return tex;
    }


    void MasterRenderer::registerTexture(const std::string& name, const char* texturePath)
    {
        registerTextureHelper(name, texturePath);
    }

    bool readImageSize(const std::string& path, int& width, int& height)
    {
        int channels = 0;

        auto bytes = UniversalFileAccessor::readBytes(path);

        if (not bytes)
            return false;

        return stbi_info_from_memory(reinterpret_cast<const unsigned char*>(bytes->data()), static_cast<int>(bytes->size()), &width, &height, &channels) == 1;
    }

    void MasterRenderer::queueRegisterGridAtlas(const std::string& name, const std::string& texturePath, int imageW, int imageH, int frameW, int frameH)
    {
        const auto slash = texturePath.find_last_of("/\\");
        const std::string fileName = slash == std::string::npos ? texturePath : texturePath.substr(slash + 1);

        const unsigned int cols = static_cast<unsigned int>(imageW / frameW);
        const unsigned int count = cols * static_cast<unsigned int>(imageH / frameH);

        std::function<OpenGLTexture(size_t)> f = [=, this](size_t oldId) {
            // Assigned, not emplaced: an atlas is not copied (its copy constructor says so)
            atlasMap[name] = GridAtlasLoader(fileName, imageW, imageH, frameW, frameH, cols, count);

            return registerTextureHelper(name, texturePath.c_str(), oldId, false);
        };

        queueRegisterTexture(name, f);
    }

    void MasterRenderer::registerAtlasTexture(const std::string& name, const char* texturePath, const char* atlasFilePath, std::unique_ptr<LoadedAtlas> atlas)
    {
        if (atlas == nullptr)
            atlasMap.emplace(name, atlasFilePath);
        else
            atlasMap.emplace(name, *atlas);

        registerTexture(name, texturePath);
    }

    void MasterRenderer::setState(const OpenGLState& state)
    {
        // Scissor
        if (currentState.scissorEnabled != state.scissorEnabled)
        {
            if (state.scissorEnabled)
                glEnable(GL_SCISSOR_TEST);
            else
                glDisable(GL_SCISSOR_TEST);
        }

        if (currentState.scissorBound != state.scissorBound)
        {
            auto& rTable = getParameter();
            const int screenHeight = rTable["ScreenHeight"].get<int>();

            //glScissor defined the box from the bottom left corner (x, y, w, h);
            // The box is in the window's units; OpenGL counts in the pixels it draws on, which a
            // dense screen has more of (displayscale.h)
            const float px = drawablePixelRatio();

            glScissor(static_cast<GLint>(std::floor(state.scissorBound.x * px)),
                      static_cast<GLint>(std::floor(((screenHeight - state.scissorBound.w) - state.scissorBound.y) * px)),
                      static_cast<GLsizei>(std::ceil(state.scissorBound.z * px)),
                      static_cast<GLsizei>(std::ceil(state.scissorBound.w * px)));
        }

        // Depth test
        if (currentState.depthTestEnabled != state.depthTestEnabled)
        {
            if (state.depthTestEnabled)
                glEnable(GL_DEPTH_TEST);
            else
                glDisable(GL_DEPTH_TEST);
        }

        if (currentState.depthFunc != state.depthFunc)
        {
            glDepthFunc(static_cast<GLenum>(state.depthFunc));
        }

        // Blend
        if (currentState.blendEnabled != state.blendEnabled)
        {
            if (state.blendEnabled)
                glEnable(GL_BLEND);
            else
                glDisable(GL_BLEND);
        }

        if (currentState.blendSrc != state.blendSrc or currentState.blendDst != state.blendDst)
        {
            glBlendFunc(static_cast<GLenum>(state.blendSrc), static_cast<GLenum>(state.blendDst));
        }

        currentState = state;
    }

    void MasterRenderer::printAllDrawCalls()
    {
#ifdef PROFILE

        for (const auto& calls : renderCallList[currentRenderList])
        {
            std::cout << "Call Key:" << calls.key << ", batchable: " << calls.batchable << ", nbElements:" << calls.data.size() << std::endl;
        }

#endif
    }

    void MasterRenderer::processRenderCall(const RenderCall& call, const RefracRef& rTable, unsigned int screenWidth, unsigned int screenHeight)
    {
        // This should never happens anymore
        // if (not call.getVisibility())
        //     return;

        if (not call.mesh)
        {
            LOG_ERROR(DOM, "Mesh not set for render call with key: " << call.key);

            return;
        }

        // Todo initialize material in another call !
        if (not call.mesh->initialized)
        {
            LOG_MILE(DOM, "Generating mesh");
            call.mesh->generateMesh();
        }

        auto materialId = call.getMaterialId();

        const auto& material = getMaterial(materialId);

        auto shaderProgram = material.shader;

        if (not shaderProgram or shaderProgram->ID < 0)
        {
            LOG_ERROR(DOM, "Shader not found");

            return;
        }

        // Todo only grab the camera when the viewport changes from last time
        glm::mat4 projection = glm::mat4(1.0f);
        glm::mat4 view = glm::mat4(1.0f);

        auto viewport = call.getViewport();

        if (viewport == 0)
        {
            projection = camera.getProjectionMatrix();
            view = camera.getViewMatrix();
        }
        else
        {
            int cameraIndex = viewport - 1;

            if (cameraIndex < 0 or static_cast<size_t>(cameraIndex) >= cameraList.size())
            {
                LOG_MILE(DOM, "Unknown viewport: " << viewport << ", defaulting to 0");
            }
            else
            {
                projection = cameraList[cameraIndex]->getProjectionMatrix();
                view = cameraList[cameraIndex]->getViewMatrix();
            }
        }

        // Todo make the scale matrix be calculated when the width/height are getting changed

        // For 2D camera viewports, use the camera's viewport dimensions for zoom support
        float effectiveWidth = static_cast<float>(screenWidth);
        float effectiveHeight = static_cast<float>(screenHeight);

        if (viewport > 0)
        {
            int camIdx = viewport - 1;

            if (camIdx >= 0 and static_cast<size_t>(camIdx) < cameraList.size())
            {
                float camW = cameraList[camIdx]->getWidth();
                float camH = cameraList[camIdx]->getHeight();

                if (camW > 0.0f)
                    effectiveWidth = camW;

                if (camH > 0.0f)
                    effectiveHeight = camH;
            }
        }

        shaderProgram->bind();

        if (call.state != currentState)
        {
            setState(call.state);
        }

        for (size_t i = 0; i < material.nbTextures; ++i)
        {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, material.textureId[i]);
            shaderProgram->setUniformValue("texture" + std::to_string(i), static_cast<int>(i));
        }

        glm::mat4 model = glm::mat4(1.0f);
        glm::mat4 scale = glm::mat4(1.0f);

        scale = glm::scale(scale, glm::vec3(2.0f / effectiveWidth, 2.0f / effectiveHeight, 1.0f));

        // Todo create a uniform feeder

        for (const auto& uniform : material.uniformMap)
        {
            switch (uniform.second.type)
            {
            case UniformType::INT:
                shaderProgram->setUniformValue(uniform.first, std::get<int>(uniform.second.value));
                break;

            case UniformType::FLOAT:
                shaderProgram->setUniformValue(uniform.first, std::get<float>(uniform.second.value));
                break;

            case UniformType::VEC2D:
                shaderProgram->setUniformValue(uniform.first, std::get<glm::vec2>(uniform.second.value));
                break;

            case UniformType::VEC3D:
                shaderProgram->setUniformValue(uniform.first, std::get<glm::vec3>(uniform.second.value));
                break;

            case UniformType::VEC4D:
                shaderProgram->setUniformValue(uniform.first, std::get<glm::vec4>(uniform.second.value));
                break;

            case UniformType::MAT4D:
                shaderProgram->setUniformValue(uniform.first, std::get<glm::mat4>(uniform.second.value));
                break;

            case UniformType::ID:
            {
                std::string id = std::get<std::string>(uniform.second.value);

                const auto& value = rTable.at(id);

                switch (value.type)
                {
                case UnionType::FLOAT:
                    shaderProgram->setUniformValue(uniform.first, value.get<float>());
                    break;

                case UnionType::INT:
                case UnionType::SIZE_T:
                    shaderProgram->setUniformValue(uniform.first, value.get<int>());
                    break;

                case UnionType::BOOL:
                    shaderProgram->setUniformValue(uniform.first, value.get<bool>());
                    break;

                case UnionType::STRING:
                default:
                    LOG_ERROR(DOM, "Cannot set uniform for id:" << id << ", Unsupported type :" << value.getTypeString());
                    break;
                }

                break;
            }
            }
        }

        shaderProgram->setUniformValue("projection", projection);
        shaderProgram->setUniformValue("model", model);
        shaderProgram->setUniformValue("scale", scale);
        shaderProgram->setUniformValue("view", view);

        // Override sWidth/sHeight with camera viewport dimensions for zoom support
        shaderProgram->setUniformValue("sWidth", effectiveWidth);
        shaderProgram->setUniformValue("sHeight", effectiveHeight);

        call.mesh->bind();

        call.mesh->openGLMesh.instanceVBO->allocate(call.data.data(), call.data.size() * sizeof(float));

        glDrawElementsInstanced(GL_TRIANGLES, call.mesh->modelInfo.nbIndices, GL_UNSIGNED_INT, 0, call.nbElements);

        // Todo only release if the shader need to change
        shaderProgram->release();
    }

    void MasterRenderer::initializeParameters()
    {
        LOG_THIS_MEMBER(DOM);

        systemParameters["ScreenWidth"] = 1.0f;
        systemParameters["ScreenHeight"] = 1.0f;
        systemParameters["CurrentTime"] = 1;
    }
}