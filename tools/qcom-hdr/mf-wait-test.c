/**
 * @file tools/qcom-hdr/mf-wait-test.c
 * @brief Deterministic asynchronous MFT tests. No video driver is loaded.
 */
#include "mf-test-headers.h"
#include <assert.h>
#include <stdio.h>

static int64_t now_us;
static int64_t ready_at;
static MediaEventType event_type;
static HRESULT event_status;
static int consumed;
static int poll_count;

/// Model a transform with multiple input credits and a delayed output.
static HRESULT get_event(DWORD flags, IMFMediaEvent **event) {
    assert(flags == MF_EVENT_FLAG_NO_WAIT);
    if (now_us < ready_at || consumed)
        return MF_E_NO_EVENTS_AVAILABLE;
    consumed = 1;
    *event = (IMFMediaEvent *)(uintptr_t)1;
    return S_OK;
}

#undef IMFMediaEventGenerator_GetEvent
#undef IMFMediaEvent_GetType
#undef IMFMediaEvent_GetStatus
#undef IMFMediaEvent_Release
#undef IMFTransform_ProcessMessage
#undef IMFSample_Release
#define IMFMediaEventGenerator_GetEvent(g, f, e) get_event(f, e)
#define IMFMediaEvent_GetType(e,t) (*(t) = event_type, S_OK)
#define IMFMediaEvent_GetStatus(e,s) (*(s) = event_status, S_OK)
#define IMFMediaEvent_Release(e) ((void)0)
#define IMFTransform_ProcessMessage(...) E_FAIL
#define IMFSample_Release(s) ((void)0)
#define av_gettime_relative() now_us
#define Sleep(t) (now_us += (t) * 1000)
#define av_log(...) ((void)0)
#define ff_encode_get_frame(...) AVERROR(EAGAIN)
#define mf_avframe_to_sample(...) AVERROR_EXTERNAL
#define av_frame_unref(...) ((void)0)
#define mf_sample_to_avpacket(...) 0
#include "mf-test-wait.h"

/// Poll the real event loop when the FFmpeg wrapper has no new input frame.
static int mf_receive_sample(AVCodecContext *ctx, IMFSample **sample, enum MFWaitMode mode) {
    MFContext *c = ctx->priv_data;
    assert(mode == MF_POLL_OUTPUT);
    ++poll_count;
    int ret = mf_wait_events(ctx, mode);
    if (ret < 0) return ret;
    if (!c->async_have_output) return AVERROR(EAGAIN);
    c->async_have_output = 0;
    *sample = (IMFSample *)(uintptr_t)1;
    return 0;
}
#include "mf-test-receive.h"

/// Check late output, async errors, missing notifications and a rejected drain.
int main(void) {
    AVFrame frame = {0};
    MFContext m = {0};
    m.frame = &frame;
    m.async_events = (IMFMediaEventGenerator *)(uintptr_t)1;
    m.async_need_input = 3;
    m.sample_sent = 1;
    m.output_wait_ms = 50;
    AVCodecContext ctx = {0};
    ctx.priv_data = &m;
    ready_at = 60000;
    event_type = ff_METransformHaveOutput;
    assert(!mf_wait_events(&ctx, MF_WAIT_OUTPUT));
    assert(now_us == 50000 && m.async_need_input == 3 && !m.async_have_output);
    assert(mf_receive_packet(&ctx, NULL) == AVERROR(EAGAIN));
    now_us = 60000;
    assert(!mf_receive_packet(&ctx, NULL));
    assert(m.async_need_input == 3 && poll_count == 2);
    assert(mf_receive_packet(&ctx, NULL) == AVERROR(EAGAIN));
    consumed = 0;
    event_type = MEError;
    assert(mf_wait_events(&ctx, MF_POLL_OUTPUT) == AVERROR_EXTERNAL);
    consumed = 0;
    event_type = ff_METransformNeedInput;
    event_status = E_FAIL;
    assert(mf_wait_events(&ctx, MF_POLL_OUTPUT) == AVERROR_EXTERNAL);
    assert(mf_send_sample(&ctx, NULL) == AVERROR_EXTERNAL && !m.draining);
    m.async_need_input = 0;
    assert(mf_wait_events(&ctx, MF_WAIT_INPUT) == AVERROR(ETIMEDOUT));
    m.draining = 1;
    assert(mf_wait_events(&ctx, MF_WAIT_OUTPUT) == AVERROR(ETIMEDOUT));
    puts("PASS 60ms late packet, input credits, error/status handling, failed drain and bounded waits");
    return 0;
}
