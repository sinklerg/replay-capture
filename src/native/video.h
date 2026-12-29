#include "vendor/nvEncodeAPI.h"

typedef struct {
    ID3D11Device *device;
    ID3D11DeviceContext *ctx;
    ID3D11Texture2D *input, *surface;
    ID3D11VideoDevice *vd;
    ID3D11VideoContext *vc;
    ID3D11VideoProcessorEnumerator *enumerator;
    ID3D11VideoProcessor *scaler;
    ID3D11VideoProcessorInputView *src;
    ID3D11VideoProcessorOutputView *dst;
    HMODULE library;
    NV_ENCODE_API_FUNCTION_LIST api;
    void *session;
    NV_ENC_REGISTERED_PTR registered;
    NV_ENC_OUTPUT_PTR output;
    UINT width, height;
    INT64 nextTime, lastKey, lastFrame;
    bool forceKey;
} Video;

static Video video;
static ScreenCapture capture;

#define REQUIRE_HR(call) do { if (FAILED(call)) return false; } while (0)
#define REQUIRE_NV(call) do { if ((call) != NV_ENC_SUCCESS) return false; } while (0)

static bool openDevice(Video *v) {
    IDXGIFactory1 *factory;
    REQUIRE_HR(CreateDXGIFactory1(&IID_IDXGIFactory1, (void**)&factory));
    IDXGIAdapter1 *adapter;
    for (UINT i = 0; SUCCEEDED(IDXGIFactory1_EnumAdapters1(factory, i, &adapter)); i++) {
        DXGI_ADAPTER_DESC1 desc;
        IDXGIAdapter1_GetDesc1(adapter, &desc);
        if (desc.VendorId == 0x10de)
            D3D11CreateDevice((IDXGIAdapter*)adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                NULL, 0, D3D11_SDK_VERSION, &v->device, NULL, &v->ctx);
        IDXGIAdapter1_Release(adapter);
        if (v->device) break;
    }
    IDXGIFactory1_Release(factory);
    return v->device != NULL;
}

static void releaseScaler(Video *v) {
    if (v->src) ID3D11VideoProcessorInputView_Release(v->src);
    if (v->dst) ID3D11VideoProcessorOutputView_Release(v->dst);
    if (v->scaler) ID3D11VideoProcessor_Release(v->scaler);
    if (v->enumerator) ID3D11VideoProcessorEnumerator_Release(v->enumerator);
    if (v->vc) ID3D11VideoContext_Release(v->vc);
    if (v->vd) ID3D11VideoDevice_Release(v->vd);
    if (v->input) ID3D11Texture2D_Release(v->input);
    v->src = NULL;
    v->dst = NULL;
    v->scaler = NULL;
    v->enumerator = NULL;
    v->vc = NULL;
    v->vd = NULL;
    v->input = NULL;
}

static bool setupSurfaces(Video *v) {
    D3D11_TEXTURE2D_DESC desc = {
        .Width = ring.width, .Height = ring.height, .MipLevels = 1, .ArraySize = 1,
        .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc.Count = 1,
        .BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE
    };
    if (!v->surface) {
        REQUIRE_HR(ID3D11Device_CreateTexture2D(v->device, &desc, NULL, &v->surface));
    }
    if (v->width == ring.width && v->height == ring.height) return true;
    desc.Width = v->width;
    desc.Height = v->height;
    REQUIRE_HR(ID3D11Device_CreateTexture2D(v->device, &desc, NULL, &v->input));
    REQUIRE_HR(ID3D11Device_QueryInterface(v->device, &IID_ID3D11VideoDevice, (void**)&v->vd));
    REQUIRE_HR(ID3D11DeviceContext_QueryInterface(v->ctx, &IID_ID3D11VideoContext, (void**)&v->vc));
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content = {
        .InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE,
        .InputFrameRate = {ring.fps, 1}, .OutputFrameRate = {ring.fps, 1},
        .InputWidth = v->width, .InputHeight = v->height,
        .OutputWidth = ring.width, .OutputHeight = ring.height,
        .Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL
    };
    REQUIRE_HR(ID3D11VideoDevice_CreateVideoProcessorEnumerator(v->vd, &content, &v->enumerator));
    REQUIRE_HR(ID3D11VideoDevice_CreateVideoProcessor(v->vd, v->enumerator, 0, &v->scaler));
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC in = {.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D};
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC out = {.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D};
    REQUIRE_HR(ID3D11VideoDevice_CreateVideoProcessorInputView(v->vd, (ID3D11Resource*)v->input,
        v->enumerator, &in, &v->src));
    REQUIRE_HR(ID3D11VideoDevice_CreateVideoProcessorOutputView(v->vd, (ID3D11Resource*)v->surface,
        v->enumerator, &out, &v->dst));
    ID3D11VideoContext_VideoProcessorSetStreamAutoProcessingMode(v->vc, v->scaler, 0, FALSE);
    int w = min(ring.width, ring.height * v->width / v->height);
    int h = min(ring.height, ring.width * v->height / v->width);
    int x = (ring.width - w) / 2, y = (ring.height - h) / 2;
    RECT target = {x, y, x + w, y + h};
    ID3D11VideoContext_VideoProcessorSetStreamDestRect(v->vc, v->scaler, 0, TRUE, &target);
    return true;
}

static bool openEncoder(Video *v, UINT maxHeight) {
    v->width = (capture.Rect.right - capture.Rect.left) & ~1u;
    v->height = (capture.Rect.bottom - capture.Rect.top) & ~1u;
    if (!v->height || !v->width) return false;
    ring.height = maxHeight ? min(maxHeight, v->height) : v->height;
    ring.width = (v->width * ring.height / v->height) & ~1u;
    if (!setupSurfaces(v)) return false;
    v->library = LoadLibraryExW(L"nvEncodeAPI64.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!v->library) return false;
    typedef NVENCSTATUS (NVENCAPI *CreateAPI)(NV_ENCODE_API_FUNCTION_LIST*);
    CreateAPI create = (CreateAPI)GetProcAddress(v->library, "NvEncodeAPICreateInstance");
    if (!create) return false;
    v->api.version = NV_ENCODE_API_FUNCTION_LIST_VER;
    REQUIRE_NV(create(&v->api));
    NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS open = {
        .version = NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS_VER, .apiVersion = NVENCAPI_VERSION,
        .deviceType = NV_ENC_DEVICE_TYPE_DIRECTX, .device = v->device
    };
    REQUIRE_NV(v->api.nvEncOpenEncodeSessionEx(&open, &v->session));
    NV_ENC_PRESET_CONFIG preset = {
        .version = NV_ENC_PRESET_CONFIG_VER, .presetCfg.version = NV_ENC_CONFIG_VER
    };
    const Tuning *t = &ring.tune;
    const GUID *presets[] = {&NV_ENC_PRESET_P1_GUID, &NV_ENC_PRESET_P2_GUID, &NV_ENC_PRESET_P3_GUID,
        &NV_ENC_PRESET_P4_GUID, &NV_ENC_PRESET_P5_GUID, &NV_ENC_PRESET_P6_GUID, &NV_ENC_PRESET_P7_GUID};
    GUID encoder = t->codec ? NV_ENC_CODEC_HEVC_GUID : NV_ENC_CODEC_H264_GUID;
    GUID speed = *presets[t->preset-1];
    REQUIRE_NV(v->api.nvEncGetEncodePresetConfigEx(v->session, encoder,
        speed, NV_ENC_TUNING_INFO_HIGH_QUALITY, &preset));
    NV_ENC_CONFIG *cfg = &preset.presetCfg;
    cfg->gopLength = (ring.fps * t->keyMs + 999)/1000;
    cfg->frameIntervalP = 1;
    cfg->rcParams.rateControlMode = t->mode == RATE_QP ? NV_ENC_PARAMS_RC_CONSTQP :
                                    t->mode == RATE_CBR ? NV_ENC_PARAMS_RC_CBR : NV_ENC_PARAMS_RC_VBR;
    cfg->rcParams.averageBitRate = ring.bitrate;
    cfg->rcParams.maxBitRate = t->mode == RATE_VBR ? t->peak * 1000000 : ring.bitrate;
    if (t->mode == RATE_QP) {
        cfg->rcParams.averageBitRate = cfg->rcParams.maxBitRate = 0;
        cfg->rcParams.constQP = (NV_ENC_QP){t->qp, t->qp, t->qp};
    }
    cfg->rcParams.enableLookahead = 0;
    cfg->rcParams.lookaheadDepth = 0;
    cfg->rcParams.multiPass = t->mode == RATE_QP ? NV_ENC_MULTI_PASS_DISABLED : (NV_ENC_MULTI_PASS)t->passes;
    cfg->rcParams.enableAQ = t->aq && t->mode != RATE_QP;
    cfg->rcParams.aqStrength = cfg->rcParams.enableAQ ? t->aq : 0;
    cfg->rcParams.zeroReorderDelay = 1;
    if (t->codec) {
        cfg->profileGUID = NV_ENC_HEVC_PROFILE_MAIN_GUID;
        cfg->encodeCodecConfig.hevcConfig.useBFramesAsRef = NV_ENC_BFRAME_REF_MODE_DISABLED;
        cfg->encodeCodecConfig.hevcConfig.idrPeriod = cfg->gopLength;
        cfg->encodeCodecConfig.hevcConfig.repeatSPSPPS = 1;
    } else {
        if (t->profile) cfg->profileGUID = t->profile == 1 ? NV_ENC_H264_PROFILE_MAIN_GUID : NV_ENC_H264_PROFILE_HIGH_GUID;
        cfg->encodeCodecConfig.h264Config.useBFramesAsRef = NV_ENC_BFRAME_REF_MODE_DISABLED;
        cfg->encodeCodecConfig.h264Config.idrPeriod = cfg->gopLength;
        cfg->encodeCodecConfig.h264Config.repeatSPSPPS = 1;
    }
    NV_ENC_INITIALIZE_PARAMS init = {
        .version = NV_ENC_INITIALIZE_PARAMS_VER, .encodeGUID = encoder,
        .presetGUID = speed, .tuningInfo = NV_ENC_TUNING_INFO_HIGH_QUALITY,
        .encodeWidth = ring.width, .encodeHeight = ring.height, .darWidth = ring.width,
        .darHeight = ring.height, .frameRateNum = ring.fps, .frameRateDen = 1,
        .enablePTD = 1, .encodeConfig = cfg
    };
    REQUIRE_NV(v->api.nvEncInitializeEncoder(v->session, &init));
    NV_ENC_REGISTER_RESOURCE reg = {
        .version = NV_ENC_REGISTER_RESOURCE_VER, .resourceType = NV_ENC_INPUT_RESOURCE_TYPE_DIRECTX,
        .resourceToRegister = v->surface, .width = ring.width, .height = ring.height,
        .bufferFormat = NV_ENC_BUFFER_FORMAT_ARGB
    };
    REQUIRE_NV(v->api.nvEncRegisterResource(v->session, &reg));
    v->registered = reg.registeredResource;
    NV_ENC_CREATE_BITSTREAM_BUFFER output = {.version = NV_ENC_CREATE_BITSTREAM_BUFFER_VER};
    REQUIRE_NV(v->api.nvEncCreateBitstreamBuffer(v->session, &output));
    v->output = output.bitstreamBuffer;
    return true;
}

static bool submitSurface(Video *v, INT64 time);

static bool encode(Video *v, ScreenCaptureFrame *frame) {
    INT64 time = frame->Time;
    INT64 step = 10000000 / ring.fps;
    if (capture.Item && time + step / 8 < v->nextTime) return true;
    if (time > v->nextTime + step) v->nextTime = time;
    v->nextTime += step;
    RECT r = frame->Rect;
    UINT width = (r.right - r.left) & ~1u, height = (r.bottom - r.top) & ~1u;
    if (!width || !height) return true;
    // Keep the registered NVENC output and packet history when the game resizes.
    if (width != v->width || height != v->height) {
        releaseScaler(v);
        v->width = width;
        v->height = height;
        if (!setupSurfaces(v)) return false;
    }
    D3D11_BOX area = {r.left, r.top, 0, r.left + v->width, r.top + v->height, 1};
    ID3D11DeviceContext_CopySubresourceRegion(v->ctx,
        (ID3D11Resource*)(v->input ? v->input : v->surface), 0, 0, 0, 0,
        (ID3D11Resource*)frame->Texture, 0, &area);
    if (v->scaler) {
        D3D11_VIDEO_PROCESSOR_STREAM stream = {.Enable = TRUE, .pInputSurface = v->src};
        REQUIRE_HR(ID3D11VideoContext_VideoProcessorBlt(v->vc, v->scaler, v->dst, 0, 1, &stream));
    }
    return submitSurface(v, time);
}

static bool submitSurface(Video *v, INT64 time) {
    NV_ENC_MAP_INPUT_RESOURCE map = {
        .version = NV_ENC_MAP_INPUT_RESOURCE_VER, .registeredResource = v->registered
    };
    REQUIRE_NV(v->api.nvEncMapInputResource(v->session, &map));
    NV_ENC_PIC_PARAMS pic = {
        .version = NV_ENC_PIC_PARAMS_VER, .inputBuffer = map.mappedResource,
        .bufferFmt = map.mappedBufferFmt, .inputWidth = ring.width, .inputHeight = ring.height,
        .outputBitstream = v->output, .pictureStruct = NV_ENC_PIC_STRUCT_FRAME, .inputTimeStamp = time
    };
    if (!v->lastKey || v->forceKey || time - v->lastKey >= ring.tune.keyMs * 10000LL)
        pic.encodePicFlags = NV_ENC_PIC_FLAG_FORCEIDR | NV_ENC_PIC_FLAG_OUTPUT_SPSPPS;
    NV_ENC_LOCK_BITSTREAM lock = {.version = NV_ENC_LOCK_BITSTREAM_VER, .outputBitstream = v->output};
    bool ok = false;
    if (v->api.nvEncEncodePicture(v->session, &pic) == NV_ENC_SUCCESS &&
        v->api.nvEncLockBitstream(v->session, &lock) == NV_ENC_SUCCESS) {
        bool key = lock.pictureType == NV_ENC_PIC_TYPE_IDR;
        if (key) {
            v->lastKey = time;
            v->forceKey = false;
        }
        v->lastFrame = time;
        ok = append(&ring.video, time, key, lock.bitstreamBufferPtr, lock.bitstreamSizeInBytes);
        v->api.nvEncUnlockBitstream(v->session, v->output);
    }
    v->api.nvEncUnmapInputResource(v->session, map.mappedResource);
    trim(time);
    return ok;
}

static void closeVideo(Video *v) {
    if (v->output) v->api.nvEncDestroyBitstreamBuffer(v->session, v->output);
    if (v->registered) v->api.nvEncUnregisterResource(v->session, v->registered);
    if (v->session) v->api.nvEncDestroyEncoder(v->session);
    if (v->library) FreeLibrary(v->library);
    releaseScaler(v);
    if (v->surface) ID3D11Texture2D_Release(v->surface);
    if (v->ctx) ID3D11DeviceContext_Release(v->ctx);
    if (v->device) ID3D11Device_Release(v->device);
    *v = (Video){0};
}
