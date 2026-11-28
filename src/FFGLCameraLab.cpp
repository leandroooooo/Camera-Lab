#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include "FFGLCameraLab.h"
#include <dshow.h>
#include <ocidl.h>
#include <algorithm>
#include <cstring>
#include <sstream>

using namespace ffglex;

namespace
{
enum CameraLabParam : unsigned int { PARAM_CAMERA_DEVICE = 0 };

const char* vertexShaderCode = R"(
#version 410 core
layout(location = 0) in vec4 vPosition;
layout(location = 1) in vec2 vUV;
out vec2 uv;
void main() { gl_Position = vPosition; uv = vUV; }
)";
const char* fragmentShaderCode = R"(
#version 410 core
uniform sampler2D cameraImage;
in vec2 uv;
out vec4 fragColor;
void main() {
    vec3 cameraColor = texture(cameraImage, vec2(uv.x, 1.0 - uv.y)).rgb;
    fragColor = vec4(cameraColor, 1.0);
}
)";

std::string WideToUtf8(const wchar_t* value)
{
    if (!value || !*value) return "Camera sem nome";
    int n = WideCharToMultiByte(CP_UTF8, 0, value, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return "Camera sem nome";
    std::vector<char> out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value, -1, out.data(), n, nullptr, nullptr);
    return std::string(out.data());
}

const CLSID CLSID_SampleGrabber_Local =
{0xC1F400A0,0x3F08,0x11D3,{0x9F,0x0B,0x00,0x60,0x08,0x03,0x9E,0x37}};
const CLSID CLSID_NullRenderer_Local =
{0xC1F400A4,0x3F08,0x11D3,{0x9F,0x0B,0x00,0x60,0x08,0x03,0x9E,0x37}};

MIDL_INTERFACE("6B652FFF-11FE-4fce-92AD-0266B5D7C78F")
ISampleGrabberLocal : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE SetOneShot(BOOL OneShot) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMediaType(const AM_MEDIA_TYPE* pType) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetConnectedMediaType(AM_MEDIA_TYPE* pType) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBufferSamples(BOOL BufferThem) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentBuffer(long* pBufferSize, long* pBuffer) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSample(IMediaSample** ppSample) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCallback(IUnknown* pCallback, long WhichMethodToCallback) = 0;
};

MIDL_INTERFACE("0579154A-2B53-4994-B0D0-E773148EFF85")
ISampleGrabberCBLocal : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE SampleCB(double SampleTime, IMediaSample* pSample) = 0;
    virtual HRESULT STDMETHODCALLTYPE BufferCB(double SampleTime, BYTE* pBuffer, long BufferLen) = 0;
};

class FrameCallback final : public ISampleGrabberCBLocal
{
public:
    FrameCallback(std::mutex* m, std::vector<std::uint8_t>* f,
                  unsigned int* w, unsigned int* h, bool* ready)
        : mutex_(m), frame_(f), width_(w), height_(h), ready_(ready) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(ISampleGrabberCBLocal)) {
            *ppv = static_cast<ISampleGrabberCBLocal*>(this);
            AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
    STDMETHODIMP_(ULONG) Release() override {
        ULONG n = static_cast<ULONG>(InterlockedDecrement(&refs_));
        if (!n) delete this;
        return n;
    }
    STDMETHODIMP SampleCB(double, IMediaSample*) override { return E_NOTIMPL; }
    STDMETHODIMP BufferCB(double, BYTE* data, long length) override
    {
        if (!data || length <= 0) return S_OK;
        const size_t expected = static_cast<size_t>(*width_) * (*height_) * 4;
        if (!expected || static_cast<size_t>(length) < expected) return S_OK;
        std::vector<std::uint8_t> copy(expected);
        std::memcpy(copy.data(), data, expected);
        std::lock_guard<std::mutex> lock(*mutex_);
        frame_->swap(copy);
        *ready_ = true;
        return S_OK;
    }
private:
    volatile LONG refs_ = 1;
    std::mutex* mutex_;
    std::vector<std::uint8_t>* frame_;
    unsigned int* width_;
    unsigned int* height_;
    bool* ready_;
};

bool ReadFriendlyName(IMoniker* moniker, std::wstring& name)
{
    IPropertyBag* bag = nullptr;
    if (FAILED(moniker->BindToStorage(nullptr, nullptr, IID_IPropertyBag,
                                      reinterpret_cast<void**>(&bag)))) return false;
    VARIANT value; VariantInit(&value);
    HRESULT hr = bag->Read(L"FriendlyName", &value, nullptr);
    if (SUCCEEDED(hr) && value.vt == VT_BSTR) name.assign(value.bstrVal);
    VariantClear(&value);
    bag->Release();
    return !name.empty();
}

HRESULT FindCaptureMoniker(const std::wstring& wanted, IMoniker** found)
{
    *found = nullptr;
    ICreateDevEnum* devEnum = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_ICreateDevEnum, reinterpret_cast<void**>(&devEnum));
    if (FAILED(hr)) return hr;
    IEnumMoniker* enumerator = nullptr;
    hr = devEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &enumerator, 0);
    devEnum->Release();
    if (hr != S_OK || !enumerator) return VFW_E_NOT_FOUND;

    IMoniker* moniker = nullptr;
    ULONG fetched = 0;
    while (enumerator->Next(1, &moniker, &fetched) == S_OK) {
        IBindCtx* context = nullptr;
        LPOLESTR display = nullptr;
        std::wstring displayName;
        if (SUCCEEDED(CreateBindCtx(0, &context))) {
            if (SUCCEEDED(moniker->GetDisplayName(context, nullptr, &display)) && display) {
                displayName.assign(display);
                CoTaskMemFree(display);
            }
            context->Release();
        }
        if (displayName == wanted) {
            *found = moniker;
            enumerator->Release();
            return S_OK;
        }
        moniker->Release();
    }
    enumerator->Release();
    return VFW_E_NOT_FOUND;
}
}

static CFFGLPluginInfo PluginInfo(
    PluginFactory<FFGLCameraLab>, "CLB1", "Camera Lab",
    2, 1, 1, 1, FF_SOURCE,
    "Camera source with selectable Windows capture devices", "Camera Lab"
);

std::vector<FFGLCameraLab::CameraDevice> FFGLCameraLab::EnumerateDevices()
{
    std::vector<CameraDevice> result;
    HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool uninit = SUCCEEDED(init);
    ICreateDevEnum* devEnum = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_ICreateDevEnum, reinterpret_cast<void**>(&devEnum));
    if (SUCCEEDED(hr)) {
        IEnumMoniker* enumerator = nullptr;
        hr = devEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &enumerator, 0);
        if (hr == S_OK && enumerator) {
            IMoniker* moniker = nullptr; ULONG fetched = 0;
            while (enumerator->Next(1, &moniker, &fetched) == S_OK) {
                CameraDevice d;
                ReadFriendlyName(moniker, d.nameWide);
                IBindCtx* context = nullptr; LPOLESTR display = nullptr;
                if (SUCCEEDED(CreateBindCtx(0, &context))) {
                    if (SUCCEEDED(moniker->GetDisplayName(context, nullptr, &display)) && display) {
                        d.monikerName.assign(display); CoTaskMemFree(display);
                    }
                    context->Release();
                }
                d.name = WideToUtf8(d.nameWide.c_str());
                if (!d.monikerName.empty()) result.push_back(std::move(d));
                moniker->Release();
            }
            enumerator->Release();
        }
        devEnum->Release();
    }
    if (uninit) CoUninitialize();
    return result;
}

FFGLCameraLab::FFGLCameraLab() : devices(EnumerateDevices())
{
    SetMinInputs(0); SetMaxInputs(0);
    unsigned int count = static_cast<unsigned int>(std::max<size_t>(1, devices.size()));
    SetOptionParamInfo(PARAM_CAMERA_DEVICE, "Camera / Dispositivo", count, 0.0f);
    if (devices.empty()) SetParamElementInfo(PARAM_CAMERA_DEVICE, 0, "Nenhuma camera encontrada", 0.0f);
    else for (unsigned int i=0; i<devices.size(); ++i)
        SetParamElementInfo(PARAM_CAMERA_DEVICE, i, devices[i].name.c_str(), static_cast<float>(i));
    FFGLLog::LogToHost(("Camera Lab: " + std::to_string(devices.size()) +
                        " dispositivo(s) DirectShow encontrado(s).").c_str());
}

FFGLCameraLab::~FFGLCameraLab() { StopCapture(); }

FFResult FFGLCameraLab::SetFloatParameter(unsigned int index, float value)
{
    if (index != PARAM_CAMERA_DEVICE) return FF_FAIL;
    int maxIndex = devices.empty() ? 0 : static_cast<int>(devices.size()) - 1;
    int next = std::max(0, std::min(static_cast<int>(value + 0.5f), maxIndex));
    if (selectedDevice.exchange(next) != next) {
        std::lock_guard<std::mutex> lock(frameMutex);
        hasFrame = false; latestFrame.clear();
    }
    return FF_SUCCESS;
}
float FFGLCameraLab::GetFloatParameter(unsigned int index)
{
    return index == PARAM_CAMERA_DEVICE ? static_cast<float>(selectedDevice.load()) : 0.0f;
}

FFResult FFGLCameraLab::InitGL(const FFGLViewportStruct* viewport)
{
    if (!shader.Compile(vertexShaderCode, fragmentShaderCode)) return FF_FAIL;
    if (!quad.Initialise()) { shader.FreeGLResources(); return FF_FAIL; }
    glGenTextures(1, &cameraTexture);
    if (!cameraTexture) { quad.Release(); shader.FreeGLResources(); return FF_FAIL; }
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
    std::vector<std::uint8_t> frame; unsigned int w=0,h=0;
    { std::lock_guard<std::mutex> lock(frameMutex);
      if (hasFrame) { frame=latestFrame; w=frameWidth; h=frameHeight; } }
    if (!frame.empty() && w && h) {
        GLint oldTex=0, oldAlign=4;
        glGetIntegerv(GL_TEXTURE_BINDING_2D,&oldTex);
        glGetIntegerv(GL_UNPACK_ALIGNMENT,&oldAlign);
        glBindTexture(GL_TEXTURE_2D,cameraTexture);
        glPixelStorei(GL_UNPACK_ALIGNMENT,4);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,static_cast<GLsizei>(w),
                     static_cast<GLsizei>(h),0,GL_BGRA,GL_UNSIGNED_BYTE,frame.data());
        glBindTexture(GL_TEXTURE_2D,static_cast<GLuint>(oldTex));
        glPixelStorei(GL_UNPACK_ALIGNMENT,oldAlign);
    }
    GLint active=GL_TEXTURE0, oldTex=0;
    glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D,&oldTex);
    glBindTexture(GL_TEXTURE_2D,cameraTexture);
    { ScopedShaderBinding bind(shader.GetGLID()); glUniform1i(imageLocation,0); quad.Draw(); }
    glBindTexture(GL_TEXTURE_2D,static_cast<GLuint>(oldTex));
    glActiveTexture(static_cast<GLenum>(active));
    return FF_SUCCESS;
}

FFResult FFGLCameraLab::DeInitGL()
{
    StopCapture();
    if (cameraTexture) { glDeleteTextures(1,&cameraTexture); cameraTexture=0; }
    quad.Release(); shader.FreeGLResources(); imageLocation=-1;
    return FF_SUCCESS;
}
void FFGLCameraLab::StartCapture()
{
    if (running.exchange(true)) return;
    captureThread=std::thread(&FFGLCameraLab::CaptureLoop,this);
}
void FFGLCameraLab::StopCapture()
{
    running.store(false);
    if (captureThread.joinable()) captureThread.join();
}

void FFGLCameraLab::CaptureLoop()
{
    HRESULT init=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    bool uninit=SUCCEEDED(init);
    int active=-1;
    IGraphBuilder* graph=nullptr;
    ICaptureGraphBuilder2* builder=nullptr;
    IMediaControl* control=nullptr;
    IBaseFilter* source=nullptr;
    IBaseFilter* grabberFilter=nullptr;
    IBaseFilter* nullRenderer=nullptr;
    ISampleGrabberLocal* grabber=nullptr;
    FrameCallback* callback=nullptr;

    auto stopGraph = [&]() {
        if (control) control->Stop();
        if (grabber) grabber->SetCallback(nullptr,0);
        if (callback) { callback->Release(); callback=nullptr; }
        if (grabber) { grabber->Release(); grabber=nullptr; }
        if (nullRenderer) { nullRenderer->Release(); nullRenderer=nullptr; }
        if (grabberFilter) { grabberFilter->Release(); grabberFilter=nullptr; }
        if (source) { source->Release(); source=nullptr; }
        if (control) { control->Release(); control=nullptr; }
        if (builder) { builder->Release(); builder=nullptr; }
        if (graph) { graph->Release(); graph=nullptr; }
        std::lock_guard<std::mutex> lock(frameMutex);
        hasFrame=false; latestFrame.clear(); frameWidth=frameHeight=0;
    };

    while (running.load()) {
        int requested=selectedDevice.load();
        if (requested != active) {
            stopGraph();
            active=requested;
            if (active < 0 || active >= static_cast<int>(devices.size())) { Sleep(80); continue; }

            HRESULT hr=CoCreateInstance(CLSID_FilterGraph,nullptr,CLSCTX_INPROC_SERVER,
                                        IID_IGraphBuilder,reinterpret_cast<void**>(&graph));
            if (SUCCEEDED(hr))
                hr=CoCreateInstance(CLSID_CaptureGraphBuilder2,nullptr,CLSCTX_INPROC_SERVER,
                                    IID_ICaptureGraphBuilder2,reinterpret_cast<void**>(&builder));
            if (SUCCEEDED(hr)) hr=builder->SetFiltergraph(graph);
            IMoniker* moniker=nullptr;
            if (SUCCEEDED(hr)) hr=FindCaptureMoniker(devices[active].monikerName,&moniker);
            if (SUCCEEDED(hr)) {
                hr=moniker->BindToObject(nullptr,nullptr,IID_IBaseFilter,
                                         reinterpret_cast<void**>(&source));
                moniker->Release();
            }
            if (SUCCEEDED(hr)) hr=graph->AddFilter(source,L"Camera Lab Capture");
            if (SUCCEEDED(hr))
                hr=CoCreateInstance(CLSID_SampleGrabber_Local,nullptr,CLSCTX_INPROC_SERVER,
                                    IID_IBaseFilter,reinterpret_cast<void**>(&grabberFilter));
            if (SUCCEEDED(hr)) hr=graph->AddFilter(grabberFilter,L"Camera Lab Frame Grabber");
            if (SUCCEEDED(hr))
                hr=grabberFilter->QueryInterface(__uuidof(ISampleGrabberLocal),
                                                  reinterpret_cast<void**>(&grabber));

            AM_MEDIA_TYPE mt{}; mt.majortype=MEDIATYPE_Video;
            mt.subtype=MEDIASUBTYPE_RGB32; mt.formattype=FORMAT_VideoInfo;
            if (SUCCEEDED(hr)) hr=grabber->SetMediaType(&mt);
            if (SUCCEEDED(hr))
                hr=CoCreateInstance(CLSID_NullRenderer_Local,nullptr,CLSCTX_INPROC_SERVER,
                                    IID_IBaseFilter,reinterpret_cast<void**>(&nullRenderer));
            if (SUCCEEDED(hr)) hr=graph->AddFilter(nullRenderer,L"Camera Lab Null Renderer");
            if (SUCCEEDED(hr))
                hr=builder->RenderStream(&PIN_CATEGORY_CAPTURE,&MEDIATYPE_Video,
                                         source,grabberFilter,nullRenderer);

            AM_MEDIA_TYPE connected{};
            if (SUCCEEDED(hr)) hr=grabber->GetConnectedMediaType(&connected);
            unsigned int w=0,h=0;
            if (SUCCEEDED(hr) && connected.formattype==FORMAT_VideoInfo &&
                connected.cbFormat>=sizeof(VIDEOINFOHEADER)) {
                auto* vih=reinterpret_cast<VIDEOINFOHEADER*>(connected.pbFormat);
                w=static_cast<unsigned int>(std::abs(vih->bmiHeader.biWidth));
                h=static_cast<unsigned int>(std::abs(vih->bmiHeader.biHeight));
            }
            if (connected.pbFormat) CoTaskMemFree(connected.pbFormat);
            if (connected.pUnk) connected.pUnk->Release();

            if (SUCCEEDED(hr) && w && h) {
                { std::lock_guard<std::mutex> lock(frameMutex);
                  frameWidth=w; frameHeight=h; hasFrame=false; latestFrame.clear(); }
                callback=new FrameCallback(&frameMutex,&latestFrame,&frameWidth,&frameHeight,&hasFrame);
                hr=grabber->SetBufferSamples(FALSE);
                if (SUCCEEDED(hr)) hr=grabber->SetCallback(callback,1);
            } else if (SUCCEEDED(hr)) hr=VFW_E_INVALIDMEDIATYPE;

            if (SUCCEEDED(hr)) hr=graph->QueryInterface(IID_IMediaControl,
                                                        reinterpret_cast<void**>(&control));
            if (SUCCEEDED(hr)) hr=control->Run();

            if (FAILED(hr)) {
                FFGLLog::LogToHost(("Camera Lab: DirectShow nao abriu " +
                    devices[active].name + " (HRESULT " +
                    std::to_string(static_cast<long>(hr)) + ")").c_str());
                stopGraph();
            } else {
                FFGLLog::LogToHost(("Camera Lab: DirectShow conectado a " +
                    devices[active].name + " (" + std::to_string(w) + "x" +
                    std::to_string(h) + ").").c_str());
            }
        }
        Sleep(10);
    }
    stopGraph();
    if (uninit) CoUninitialize();
}
