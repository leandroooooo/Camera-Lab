#pragma once

#include <FFGLSDK.h>
#include <atomic>
#include <cstdint>
#include <mutex>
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

private:
    void StartCapture();
    void StopCapture();
    void CaptureLoop();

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
