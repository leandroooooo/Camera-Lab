// Windows.h must precede FFGLSDK/COM headers so MSG and LPMSG are declared.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include "FFGLCameraLab.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
#include <utility>
#include <sstream>

using Microsoft::WRL::ComPtr;
using namespace ffglex;

namespace
{
enum CameraLabParam : unsigned int
{
    PARAM_CAMERA_DEVICE = 0
};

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
    vec3 cameraColor = texture(cameraImage, vec2(uv.x, 1.0 - uv.y)).rgb;
    fragColor = vec4(cameraColor, 1.0);
}
)";

std::string WideToUtf8(const wchar_t* value)
{
    if (!value || !*value)
        return "Camera sem nome";

    const int required = WideCharToMultiByte(CP_UTF8, 0, value, -1, nullptr, 0, nullptr, nullptr);
    if (required <= 1)
        return "Camera sem nome";

    std::vector<char> buffer(static_cast<size_t>(required), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value, -1, buffer.data(), required, nullptr, nullptr);
    return std::string(buffer.data());
}
}

static CFFGLPluginInfo PluginInfo(
    PluginFactory<FFGLCameraLab>,
    "CLB1",
    "Camera Lab",
    2, 1,
    1, 1,
    FF_SOURCE,
    "Camera source with selectable Windows capture devices",
    "Camera Lab"
);

std::vector<FFGLCameraLab::CameraDevice> FFGLCameraLab::EnumerateDevices()
{
    std::vector<CameraDevice> result;

    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninitializeCom = SUCCEEDED(comResult);
    HRESULT hr = MFStartup(MF_VERSION);
    if (FAILED(hr))
    {
        if (uninitializeCom) CoUninitialize();
        return result;
    }

    ComPtr<IMFAttributes> attributes;
    IMFActivate** activations = nullptr;
    UINT32 count = 0;

    hr = MFCreateAttributes(&attributes, 1);
    if (SUCCEEDED(hr))
        hr = attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                                 MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (SUCCEEDED(hr))
        hr = MFEnumDeviceSources(attributes.Get(), &activations, &count);

    if (SUCCEEDED(hr))
    {
        for (UINT32 i = 0; i < count; ++i)
        {
            CameraDevice device;
            WCHAR* friendlyName = nullptr;
            WCHAR* symbolicLink = nullptr;
            UINT32 friendlyLength = 0;
            UINT32 linkLength = 0;

            if (SUCCEEDED(activations[i]->GetAllocatedString(
                    MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &friendlyName, &friendlyLength)))
            {
                device.name = WideToUtf8(friendlyName);
                CoTaskMemFree(friendlyName);
            }

            if (SUCCEEDED(activations[i]->GetAllocatedString(
                    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
                    &symbolicLink, &linkLength)))
            {
                device.symbolicLink.assign(symbolicLink);
                CoTaskMemFree(symbolicLink);
            }

            if (!device.symbolicLink.empty())
            {
                if (device.name.empty())
                    device.name = "Camera " + std::to_string(i + 1);
                result.push_back(std::move(device));
            }
        }
    }

    if (activations)
    {
        for (UINT32 i = 0; i < count; ++i)
            activations[i]->Release();
        CoTaskMemFree(activations);
    }

    attributes.Reset();
    MFShutdown();
    if (uninitializeCom)
        CoUninitialize();

    return result;
}

FFGLCameraLab::FFGLCameraLab()
    : devices(EnumerateDevices())
{
    SetMinInputs(0);
    SetMaxInputs(0);

    const unsigned int optionCount = static_cast<unsigned int>(
        std::max<size_t>(1, devices.size()));
    SetOptionParamInfo(PARAM_CAMERA_DEVICE, "Camera / Dispositivo", optionCount, 0.0f);

    if (devices.empty())
    {
        SetParamElementInfo(PARAM_CAMERA_DEVICE, 0, "Nenhuma camera encontrada", 0.0f);
    }
    else
    {
        for (unsigned int i = 0; i < devices.size(); ++i)
            SetParamElementInfo(PARAM_CAMERA_DEVICE, i, devices[i].name.c_str(),
                                static_cast<float>(i));
    }

    FFGLLog::LogToHost(("Camera Lab: " + std::to_string(devices.size()) +
                        " dispositivo(s) de captura encontrado(s).").c_str());
}

FFGLCameraLab::~FFGLCameraLab()
{
    StopCapture();
}

FFResult FFGLCameraLab::SetFloatParameter(unsigned int index, float value)
{
    if (index != PARAM_CAMERA_DEVICE)
        return FF_FAIL;

    const int maxIndex = devices.empty() ? 0 : static_cast<int>(devices.size()) - 1;
    const int requested = static_cast<int>(value + 0.5f);
    const int nextDevice = std::max(0, std::min(requested, maxIndex));
    if (selectedDevice.exchange(nextDevice) != nextDevice)
    {
        std::lock_guard<std::mutex> lock(frameMutex);
        hasFrame = false;
        latestFrame.clear();
    }
    return FF_SUCCESS;
}

float FFGLCameraLab::GetFloatParameter(unsigned int index)
{
    if (index == PARAM_CAMERA_DEVICE)
        return static_cast<float>(selectedDevice.load());
    return 0.0f;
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
    HRESULT startupResult = MFStartup(MF_VERSION);
    if (FAILED(startupResult))
    {
        running.store(false);
        if (uninitializeCom) CoUninitialize();
        return;
    }

    ComPtr<IMFMediaSource> mediaSource;
    ComPtr<IMFSourceReader> reader;
    int activeDevice = -1;
    unsigned int width = 0;
    unsigned int height = 0;
    bool loggedFirstFrame = false;

    while (running.load())
    {
        const int requestedDevice = selectedDevice.load();
        if (requestedDevice != activeDevice)
        {
            reader.Reset();
            if (mediaSource)
                mediaSource->Shutdown();
            mediaSource.Reset();
            width = height = 0;
            loggedFirstFrame = false;
            activeDevice = requestedDevice;

            if (activeDevice >= 0 && activeDevice < static_cast<int>(devices.size()))
            {
                ComPtr<IMFAttributes> attributes;
                HRESULT hr = MFCreateAttributes(&attributes, 4);
                if (SUCCEEDED(hr))
                    hr = attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                                             MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
                if (SUCCEEDED(hr))
                    hr = attributes->SetString(
                        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
                        devices[activeDevice].symbolicLink.c_str());
                if (SUCCEEDED(hr))
                    hr = attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
                if (SUCCEEDED(hr))
                    hr = attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, FALSE);
                if (SUCCEEDED(hr))
                    hr = MFCreateDeviceSource(attributes.Get(), &mediaSource);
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
                if (SUCCEEDED(hr))
                    hr = reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                                                     &actualType);
                if (SUCCEEDED(hr))
                    hr = MFGetAttributeSize(actualType.Get(), MF_MT_FRAME_SIZE, &width, &height);

                if (FAILED(hr))
                {
                    reader.Reset();
                    if (mediaSource)
                        mediaSource->Shutdown();
                    mediaSource.Reset();
                    width = height = 0;
                    FFGLLog::LogToHost(("Camera Lab: falha ao abrir " +
                                        devices[activeDevice].name + " (HRESULT " +
                                        std::to_string(static_cast<long>(hr)) + ")").c_str());
                }
                else
                {
                    FFGLLog::LogToHost(("Camera Lab: usando " +
                                        devices[activeDevice].name).c_str());
                }
            }
        }

        if (!reader || width == 0 || height == 0)
        {
            Sleep(50);
            continue;
        }

        DWORD streamIndex = 0;
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        ComPtr<IMFSample> sample;
        HRESULT hr = reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0,
                                        &streamIndex, &flags, &timestamp, &sample);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM))
        {
            FFGLLog::LogToHost(("Camera Lab: ReadSample falhou (HRESULT " +
                                std::to_string(static_cast<long>(hr)) + ", flags " +
                                std::to_string(flags) + ")").c_str());
            reader.Reset();
            if (mediaSource)
                mediaSource->Shutdown();
            mediaSource.Reset();
            activeDevice = -1;
            continue;
        }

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
                if (!loggedFirstFrame)
                {
                    FFGLLog::LogToHost(("Camera Lab: primeiro quadro recebido " +
                                        std::to_string(width) + "x" +
                                        std::to_string(height) + ", bytes " +
                                        std::to_string(currentLength)).c_str());
                    loggedFirstFrame = true;
                }
            }
            else if (!loggedFirstFrame)
            {
                FFGLLog::LogToHost(("Camera Lab: quadro menor que o esperado (recebido " +
                                    std::to_string(currentLength) + ", esperado " +
                                    std::to_string(required) + ")").c_str());
            }
            buffer->Unlock();
        }
    }

    reader.Reset();
    if (mediaSource)
        mediaSource->Shutdown();
    mediaSource.Reset();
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
