// Windows.h must precede FFGLSDK/COM headers so MSG and LPMSG are declared.
#include <Windows.h>

#include "FFGLCameraLab.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>

using Microsoft::WRL::ComPtr;
using namespace ffglex;

namespace
{
const char* vertexShaderCode = R"(
#version 410 core
layout(location = 0) in vec4 vPosition;
layout(location = 1) in vec2 vUV;
out vec2 uv;
void main()
{
    gl_Position = vPosition;
    uv = vUV;
}
)";

const char* fragmentShaderCode = R"(
#version 410 core
uniform sampler2D cameraImage;
in vec2 uv;
out vec4 fragColor;
void main()
{
    // Media Foundation RGB32 leaves the unused alpha byte at zero.
    // Force opaque output so Resolume does not composite the camera as transparent.
    vec3 cameraColor = texture(cameraImage, vec2(uv.x, 1.0 - uv.y)).rgb;
    fragColor = vec4(cameraColor, 1.0);
}
)";
}

static CFFGLPluginInfo PluginInfo(
    PluginFactory<FFGLCameraLab>,
    "CLB1",
    "Camera Lab",
    2, 1,
    1, 0,
    FF_SOURCE,
    "Camera source with Windows Media Foundation capture",
    "Camera Lab"
);

FFGLCameraLab::FFGLCameraLab()
{
    SetMinInputs(0);
    SetMaxInputs(0);
}

FFGLCameraLab::~FFGLCameraLab()
{
    StopCapture();
}

FFResult FFGLCameraLab::InitGL(const FFGLViewportStruct* viewport)
{
    if (!shader.Compile(vertexShaderCode, fragmentShaderCode))
        return FF_FAIL;

    if (!quad.Initialise())
    {
        shader.FreeGLResources();
        return FF_FAIL;
    }

    glGenTextures(1, &cameraTexture);
    if (cameraTexture == 0)
    {
        quad.Release();
        shader.FreeGLResources();
        return FF_FAIL;
    }

    glBindTexture(GL_TEXTURE_2D, cameraTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    imageLocation = shader.FindUniform("cameraImage");
    StartCapture();

    return CFFGLPlugin::InitGL(viewport);
}

FFResult FFGLCameraLab::ProcessOpenGL(ProcessOpenGLStruct*)
{
    std::vector<std::uint8_t> frame;
    unsigned int width = 0;
    unsigned int height = 0;

    {
        std::lock_guard<std::mutex> lock(frameMutex);
        if (hasFrame)
        {
            frame = latestFrame;
            width = frameWidth;
            height = frameHeight;
        }
    }

    if (!frame.empty() && width > 0 && height > 0)
    {
        GLint previousTexture = 0;
        GLint previousAlignment = 4;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &previousAlignment);

        glBindTexture(GL_TEXTURE_2D, cameraTexture);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8,
                     static_cast<GLsizei>(width), static_cast<GLsizei>(height),
                     0, GL_BGRA, GL_UNSIGNED_BYTE, frame.data());

        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
        glPixelStorei(GL_UNPACK_ALIGNMENT, previousAlignment);
    }

    GLint previousActiveTexture = GL_TEXTURE0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glActiveTexture(GL_TEXTURE0);

    GLint previousTexture = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
    glBindTexture(GL_TEXTURE_2D, cameraTexture);

    {
        ScopedShaderBinding shaderBinding(shader.GetGLID());
        glUniform1i(imageLocation, 0);
        quad.Draw();
    }

    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
    glActiveTexture(static_cast<GLenum>(previousActiveTexture));
    return FF_SUCCESS;
}

FFResult FFGLCameraLab::DeInitGL()
{
    StopCapture();

    if (cameraTexture != 0)
    {
        glDeleteTextures(1, &cameraTexture);
        cameraTexture = 0;
    }

    quad.Release();
    shader.FreeGLResources();
    imageLocation = -1;
    return FF_SUCCESS;
}

void FFGLCameraLab::StartCapture()
{
    if (running.exchange(true))
        return;

    captureThread = std::thread(&FFGLCameraLab::CaptureLoop, this);
}

void FFGLCameraLab::StopCapture()
{
    running.store(false);
    if (captureThread.joinable())
        captureThread.join();
}

void FFGLCameraLab::CaptureLoop()
{
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninitializeCom = SUCCEEDED(comResult);

    HRESULT hr = MFStartup(MF_VERSION);
    if (FAILED(hr))
    {
        running.store(false);
        if (uninitializeCom) CoUninitialize();
        return;
    }

    ComPtr<IMFAttributes> attributes;
    ComPtr<IMFMediaSource> mediaSource;
    ComPtr<IMFSourceReader> reader;
    IMFActivate** devices = nullptr;
    UINT32 deviceCount = 0;

    hr = MFCreateAttributes(&attributes, 1);
    if (SUCCEEDED(hr))
        hr = attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                                 MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (SUCCEEDED(hr))
        hr = MFEnumDeviceSources(attributes.Get(), &devices, &deviceCount);

    if (SUCCEEDED(hr) && deviceCount > 0)
        hr = devices[0]->ActivateObject(IID_PPV_ARGS(&mediaSource));

    if (devices)
    {
        for (UINT32 i = 0; i < deviceCount; ++i)
            devices[i]->Release();
        CoTaskMemFree(devices);
    }

    if (SUCCEEDED(hr))
        hr = MFCreateSourceReaderFromMediaSource(mediaSource.Get(), nullptr, &reader);

    ComPtr<IMFMediaType> outputType;
    if (SUCCEEDED(hr))
        hr = MFCreateMediaType(&outputType);
    if (SUCCEEDED(hr))
        hr = outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr))
        hr = outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (SUCCEEDED(hr))
        hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                                         nullptr, outputType.Get());

    ComPtr<IMFMediaType> actualType;
    UINT32 width = 0;
    UINT32 height = 0;
    if (SUCCEEDED(hr))
        hr = reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &actualType);
    if (SUCCEEDED(hr))
        hr = MFGetAttributeSize(actualType.Get(), MF_MT_FRAME_SIZE, &width, &height);

    while (running.load() && SUCCEEDED(hr) && width > 0 && height > 0)
    {
        DWORD streamIndex = 0;
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;

        hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0,
                                &streamIndex, &flags, &timestamp, &sample);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM))
            break;

        if (!sample)
            continue;

        ComPtr<IMFMediaBuffer> buffer;
        hr = sample->ConvertToContiguousBuffer(&buffer);
        if (FAILED(hr))
            continue;

        BYTE* bytes = nullptr;
        DWORD maxLength = 0;
        DWORD currentLength = 0;
        hr = buffer->Lock(&bytes, &maxLength, &currentLength);
        if (SUCCEEDED(hr))
        {
            const size_t required = static_cast<size_t>(width) * height * 4;
            if (currentLength >= required)
            {
                std::vector<std::uint8_t> copy(required);
                std::memcpy(copy.data(), bytes, required);

                std::lock_guard<std::mutex> lock(frameMutex);
                latestFrame.swap(copy);
                frameWidth = width;
                frameHeight = height;
                hasFrame = true;
            }
            buffer->Unlock();
        }
    }

    reader.Reset();
    mediaSource.Reset();
    attributes.Reset();
    MFShutdown();

    {
        std::lock_guard<std::mutex> lock(frameMutex);
        hasFrame = false;
        latestFrame.clear();
    }

    running.store(false);
    if (uninitializeCom)
        CoUninitialize();
}
