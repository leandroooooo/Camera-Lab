#pragma once

#include <FFGLSDK.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class FFGLCameraLab final : public CFFGLPlugin
{
public:
    FFGLCameraLab();
    ~FFGLCameraLab() override;
    FFResult InitGL(const FFGLViewportStruct* viewport) override;
    FFResult ProcessOpenGL(ProcessOpenGLStruct* data) override;
    FFResult DeInitGL() override;
    FFResult SetFloatParameter(unsigned int index, float value) override;
    float GetFloatParameter(unsigned int index) override;

private:
    struct CameraDevice
    {
        std::string name;
        std::wstring nameWide;
        std::wstring monikerName;
    };
    static std::vector<CameraDevice> EnumerateDevices();
    void StartCapture();
    void StopCapture();
    void CaptureLoop();

    std::vector<CameraDevice> devices;
    std::atomic<int> selectedDevice{0};
    std::atomic<bool> running{false};
    std::thread captureThread;
    std::mutex frameMutex;
    std::vector<std::uint8_t> latestFrame;
    unsigned int frameWidth = 0;
    unsigned int frameHeight = 0;
    bool hasFrame = false;
    ffglex::FFGLShader shader;
    ffglex::FFGLScreenQuad quad;
    GLuint cameraTexture = 0;
    GLint imageLocation = -1;
};
