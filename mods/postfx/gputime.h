// Test tool: how long the graphics card works on each step of a frame (its own clock: timestamp queries). Off unless the environment has DS2_GPUTIME=1;
// then the log gets one line of averages every 300 frames: "gputime: world 1.20, depth 0.31, ..." (milliseconds per frame).
// Included by post.cpp, which places the marks; a mark's name stands for the work since the mark before it.
// NVIDIA's driver answers no timestamp in a frame that uses its own depth copy (nvdepth.h): measure there with DS2_SSAO_DEPTH=replay, which draws the depth
// again (dearer world, same passes after it).
#pragma once

namespace gputime {

constexpr int kMarks = 24, kRing = 8;
struct Frame {
    IDirect3DQuery9 *disjoint = nullptr, *freq = nullptr, *stamp[kMarks] = {};
    const char* name[kMarks] = {};
    int n = 0;
    bool open = false, sent = false;
};
Frame g_ring[kRing];
int g_at = 0, g_frames = 0, g_skipped = 0;
struct Sum {
    const char* name;
    double ms;
};
std::vector<Sum> g_sums;

bool On() {
    static const bool on = GetEnvironmentVariableA("DS2_GPUTIME", nullptr, 0) != 0;
    return on;
}

void Release() {
    for (Frame& f : g_ring) {
        ::Release(f.disjoint), ::Release(f.freq);
        for (auto*& q : f.stamp) ::Release(q);
        f = Frame{};
    }
}

void Mark(IDirect3DDevice9* dev, const char* name) {
    if (!On()) return;
    Frame& f = g_ring[g_at];
    if (!f.open || f.n == kMarks) return;
    if (!f.stamp[f.n] && FAILED(dev->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &f.stamp[f.n]))) return;
    f.stamp[f.n]->Issue(D3DISSUE_END);
    f.name[f.n++] = name;
}

void Collect(Frame& f) {
    BOOL disjoint = TRUE;
    UINT64 freq = 0, t[kMarks] = {};
    f.sent = false;
    const HRESULT a = f.disjoint->GetData(&disjoint, sizeof(disjoint), 0), b0 = f.freq->GetData(&freq, sizeof(freq), 0);
    bool ok = a == S_OK && b0 == S_OK && !disjoint && freq;
    HRESULT stamp = S_OK;
    int answers = 0;
    for (int i = 0; i < f.n; ++i) {
        const HRESULT hr = f.stamp[i]->GetData(&t[i], sizeof(t[i]), D3DGETDATA_FLUSH);
        if (hr == S_OK) ++answers;
        else stamp = hr;
    }
    ok = ok && answers == f.n;
    if (!ok) {
        if (++g_skipped == 300) ds2::log().Write("gputime: no answers: disjoint 0x%lX %d, frequency 0x%lX, %d of %d marks, 0x%lX", a, disjoint, b0, answers, f.n, stamp);
        return;
    }
    for (int i = 1; i < f.n; ++i) {
        const double ms = 1000.0 * static_cast<double>(t[i] - t[i - 1]) / static_cast<double>(freq);
        Sum* s = nullptr;
        for (Sum& x : g_sums)
            if (!std::strcmp(x.name, f.name[i])) s = &x;
        if (!s) g_sums.push_back({f.name[i], 0}), s = &g_sums.back();
        s->ms += ms;
    }
    if (++g_frames < 300) return;
    std::string line = "gputime:";
    double all = 0;
    char b[96];
    for (const Sum& x : g_sums) all += x.ms / g_frames, sprintf_s(b, " %s %.2f,", x.name, x.ms / g_frames), line += b;
    sprintf_s(b, " together %.2f ms (%d frames, %d without an answer)", all, g_frames, g_skipped);
    ds2::log().Write("%s%s", line.c_str(), b);
    g_sums.clear(), g_frames = g_skipped = 0;
}

// Once per frame, before Present.
void NextFrame(IDirect3DDevice9* dev) {
    if (!On()) return;
    Mark(dev, "interface");
    Frame& f = g_ring[g_at];
    if (f.open) f.freq->Issue(D3DISSUE_END), f.disjoint->Issue(D3DISSUE_END), f.open = false, f.sent = true;
    g_at = (g_at + 1) % kRing;
    Frame& next = g_ring[g_at];
    if (next.sent) Collect(next);
    next.n = 0;
    if ((!next.disjoint && FAILED(dev->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &next.disjoint))) ||
        (!next.freq && FAILED(dev->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &next.freq))))
        return;
    next.disjoint->Issue(D3DISSUE_BEGIN);
    next.open = true;
    Mark(dev, "start");
}

}  // namespace gputime
