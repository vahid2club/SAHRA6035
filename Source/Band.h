// Parts, built-in synth and tempo-synced audio loop
enum Part { P_ARP, P_GTR, P_DRUM, P_CHORD, P_BASS, P_LOOP, P_SOLO, P_CL, P_ROLL, PARTS };
struct RollNote { double start = 0, len = 0.25; int pitch = 60, vel = 100; bool mute = false, sel = false; };
static const int partChannel[PARTS] = { 1, 2, 10, 3, 4, 16, 5, 6, 7 };
constexpr int LEADS = 10, LEAD_TONES = 5, HOSTS = PARTS + LEADS - 1;   // ten lead sounds, five built-in tones
static const char* leadSoundName[LEAD_TONES] = { "Synth lead", "Piano", "Organ", "Strings", "Flute" };
static const char* partName[PARTS] = { "ARP", "GUITAR", "DRUM", "CHORD", "BASS", "LOOP", "LEAD", "LOOP MACHINE", "PIANO ROLL" };

struct Synth
{
    enum Kind { Pluck, String_, Pad, Bass, Drum, Lead };
    double bend = 0;   // semitones, lead only
    Sampler smp[PARTS];
    std::atomic<int> scale[12] {};   // cents per key: -50 koron, +50 sori
    std::atomic<int> key { 0 };      // program transpose; the scale moves with it
    struct V { bool active = false, released = false; int part = 0, note = 0, kind = 0, pos = 0, len = 2;
               float vel = 0, env = 0, lp = 0; int art = 0, slide = 0, pan = 64; double from = 0, length = 1; double t = 0, ph = 0, ph2 = 0, freq = 440; std::vector<float> ks;
               std::shared_ptr<const SampleSet> set; const SampleSet::Zone* zone = nullptr; double at = 0; };
    V v[64];
    double sr = 44100;
    Random rnd;
    void prepare(double rate) { sr = rate; for (auto& x : v) { x.ks.assign((size_t) (rate / 20.0) + 4, 0.0f); x.active = false; } }
    void reset() { for (auto& x : v) x.active = false; }
    void on(int part, int note, int velocity, bool strummed, int art = 0, int slide = 0, double from = 0, double length = 1, int pan = 64)
    {
        V* x = &v[0];
        for (auto& c : v) { if (!c.active) { x = &c; break; } if (c.t > x->t) x = &c; }
        if (x->ks.empty()) return;
        x->active = true; x->released = false; x->part = part; x->note = note; x->vel = velocity / 127.0f;
        x->art = art; x->slide = slide; x->from = from; x->length = length; x->pan = pan;
        x->t = x->ph = x->ph2 = 0; x->env = slide == 2 ? 1.0f : 0.0f;   // legato: no new attack
        x->lp = 0;
        const int cents = part == P_DRUM ? 0 : scale[((note - key.load()) % 12 + 12) % 12].load();
        x->freq = 440.0 * std::pow(2.0, (note - 69 + cents / 100.0) / 12.0);
        x->set = part == P_DRUM ? nullptr : smp[part].get(); x->zone = nullptr; x->at = 0;
        if (x->set != nullptr) x->zone = x->set->nearest(note);
        x->kind = part == P_SOLO || part == P_ROLL ? Lead : part == P_DRUM ? Drum : part == P_BASS ? Bass : part == P_GTR || strummed ? String_ : part == P_CHORD ? Pad : Pluck;
        if (x->zone == nullptr && x->kind == String_)   // Karplus-Strong: a burst of noise in a delay line
        {
            x->len = jlimit(2, (int) x->ks.size() - 1, roundToInt(sr / x->freq)); x->pos = 0;
            float last = 0;
            for (int i = 0; i < x->len; ++i) { last = 0.5f * (last + rnd.nextFloat() * 2 - 1); x->ks[(size_t) i] = last; }
        }
    }
    void off(int part, int note) { for (auto& x : v) if (x.active && x.part == part && x.note == note) x.released = true; }
    void releaseAll() { for (auto& x : v) if (x.part != P_SOLO) x.released = true; }   // live lead notes ring on
    float next(V& x)
    {
        const double dt = 1.0 / sr, tau = MathConstants<double>::twoPi;
        x.t += dt;
        double semi = 0;
        if (x.kind == Bass)
        {
            const double glide = x.slide >= 5 ? 0.06 : x.slide == 3 ? 0.14 : 0.11;
            if (x.slide != 0 && x.slide != 4) semi = x.from * jmax(0.0, 1.0 - x.t / glide);
            if (x.slide == 4) semi = -7.0 * jlimit(0.0, 1.0, (x.t - (x.length - 0.14)) / 0.14);   // slide out
        }
        if (x.zone != nullptr)
        {
            auto& m = smp[x.part];
            const float attack = jmax(2, m.attack.load()) / 1000.0f, release = jmax(5, m.release.load()) / 1000.0f;
            if (x.released) x.env -= (float) (dt / release); else x.env = jmin(1.0f, x.env + (float) dt / attack);
            const auto& z = *x.zone; const float* d = z.audio.getReadPointer(0); const int len = z.audio.getNumSamples();
            // sustain loop: the second half, with its end faded into what leads up to its start
            const double from = len * 0.5, to = len * 0.95, fade = len * 0.1; const bool looped = m.loop.load() != 0;
            if (looped) while (x.at >= to) x.at -= to - from;
            if ((x.released && x.env <= 0) || x.at >= len - 1) { x.active = false; return 0; }
            auto read = [&](double p) { const int i = jlimit(0, len - 2, (int) p); const float f = (float) (p - i); return d[i] + f * (d[i + 1] - d[i]); };
            float out = read(x.at);
            if (looped && x.at > to - fade) { const float k = (float) ((x.at - (to - fade)) / fade); out = out * (1 - k) + read(x.at - (to - from)) * k; }
            if (x.kind == Lead) semi += bend;
            x.at += z.rate * dt * (x.freq / 440.0) * std::pow(2.0, (69 - z.root + m.tune.load() + semi) / 12.0);
            const float c = m.cutoff.load() / 100.0f;
            x.lp += jmin(1.0f, c * c + 0.002f) * (out - x.lp);
            return x.lp * x.env * x.vel * m.vol.load() / 25.0f;
        }
        if (x.kind == Lead) semi = bend + (x.art == 0 || x.art == 4 ? 0.22 : 0.0) * std::sin(tau * 5.5 * x.t) * jlimit(0.0, 1.0, (x.t - 0.35) * 3.0);
        x.ph = std::fmod(x.ph + x.freq * (semi != 0 ? std::pow(2.0, semi / 12.0) : 1.0) * dt, 1.0); x.ph2 = std::fmod(x.ph2 + x.freq * 1.006 * dt, 1.0);
        float s = 0;
        if (x.kind == Drum)
        {
            const float noise = rnd.nextFloat() * 2 - 1;
            const int n = x.note;
            double decay = 0.08;
            x.lp += 0.45f * (noise - x.lp);
            const float high = noise - x.lp;
            if (n == 35 || n == 36) { decay = 0.16; s = (float) std::sin(tau * (48 * x.t + 3.2 * (1 - std::exp(-x.t * 32)))) * 1.6f; }
            else if (n >= 38 && n <= 40) { decay = 0.11; s = noise * 0.7f + (float) std::sin(tau * 185 * x.t) * 0.6f; }
            else if (n == 42 || n == 44) { decay = 0.035; s = high; }
            else if (n == 46) { decay = 0.22; s = high; }
            else if (n == 49 || n == 51 || n == 52 || n == 55 || n == 57 || n == 59) { decay = 0.6; s = high * 0.8f; }
            else if (n >= 41 && n <= 50) { decay = 0.18; s = (float) std::sin(tau * (70 + (n - 41) * 14) * x.t); }
            else s = (float) std::sin(tau * x.freq * x.t);
            const float e = (float) std::exp(-x.t / decay);
            if (e < 0.002f) x.active = false;
            return s * e * x.vel;
        }
        const bool soft = x.kind == Pad || (x.kind == Lead && x.art == 3);
        const float attack = soft ? 0.12f : x.kind == Lead && x.art == 4 ? 0.04f : 0.003f, release = soft ? 0.3f : x.kind == Lead && x.art == 1 ? 0.18f : x.kind == String_ ? 0.09f : 0.05f;
        if (x.released) x.env -= (float) (dt / release) * jmax(x.env, 0.05f) * 3.0f;
        else x.env = jmin(1.0f, x.env + (float) dt / attack);
        if (x.released && x.env <= 0.001f) { x.active = false; return 0; }
        if (x.kind == String_)
        {
            const int nx = (x.pos + 1) % x.len;
            s = x.ks[(size_t) x.pos];
            x.ks[(size_t) x.pos] = 0.498f * (s + x.ks[(size_t) nx]);
            x.pos = nx; s *= 1.4f;
            if (x.t > 8) x.active = false;
        }
        else if (x.kind == Pad)
        {
            x.lp += 0.12f * ((float) (x.ph + x.ph2 - 1.0) - x.lp);
            s = x.lp * 0.8f;
        }
        else if (x.kind == Bass)
        {
            // 0 alternate, 1 middle, 2 index, 3 ghost, 4 harmonic, 5 perc right, 6 tapping, 7 slap, 8 pop, 9 ghost slap, 10 perc left
            static const float tone[] = { 0.07f, 0.055f, 0.095f, 0.05f, 0.02f, 0.12f, 0.2f, 0.32f, 0.5f, 0.3f, 0.08f };
            const float noise = rnd.nextFloat() * 2 - 1, saw = (float) (2 * x.ph - 1), sine = (float) std::sin(tau * x.ph);
            x.lp += tone[jlimit(0, 10, x.art)] * (saw - x.lp);
            auto fall = [&](double time) { return (float) std::exp(-x.t / time); };
            switch (x.art)
            {
                case 3:  s = (sine * 0.5f + noise * 0.25f) * fall(0.06); break;
                case 4:  s = sine * 0.8f * fall(1.2); break;
                case 5:  s = noise * fall(0.015) + sine * 0.6f * fall(0.12); break;
                case 6:  s = sine * 0.6f + x.lp * 0.7f * fall(0.35); break;
                case 7:  s = sine * 0.6f + x.lp * 1.1f * fall(0.25) + noise * 0.8f * fall(0.008); break;
                case 8:  s = sine * 0.35f + x.lp * 1.2f * fall(0.18) + noise * 0.9f * fall(0.006); break;
                case 9:  s = (noise * 0.6f + x.lp) * fall(0.035); break;
                case 10: s = noise * 0.35f * fall(0.03) + sine * fall(0.05); break;
                default: s = sine * 0.9f + x.lp * 0.5f; break;
            }
        }
        else if (x.kind == Lead)
        {
            const double w = tau * x.ph;
            if (x.art == 1)   // piano
                s = (float) ((std::sin(w) + 0.5 * std::sin(2 * w) * std::exp(-x.t * 2.0) + 0.3 * std::sin(3 * w) * std::exp(-x.t * 4.0)) * std::exp(-x.t * 0.9) * 0.75);
            else if (x.art == 2) s = (float) ((std::sin(w) + 0.6 * std::sin(2 * w) + 0.35 * std::sin(4 * w)) * 0.5);   // organ
            else if (x.art == 3) { x.lp += 0.14f * ((float) (x.ph + x.ph2 - 1.0) - x.lp); s = x.lp * 0.9f; }   // strings
            else if (x.art == 4) s = (float) (std::sin(w) + 0.12 * std::sin(2 * w)) * 0.75f + (rnd.nextFloat() - 0.5f) * 0.07f;   // flute
            else
            {
                x.lp += 0.28f * ((float) (2 * x.ph - 1) * 0.7f + (x.ph < 0.5 ? 0.3f : -0.3f) - x.lp);
                s = x.lp;
            }
        }
        else s = (float) (4 * std::abs(x.ph - 0.5) - 1) * (float) std::exp(-x.t * 2.5);
        return s * x.env * x.vel;
    }
    void render(float* left, float* right)   // one stereo sum per part; the mixer does the rest
    {
        for (int p = 0; p < PARTS; ++p) left[p] = right[p] = 0;
        for (auto& x : v) if (x.active)
        {
            const float s = next(x) * 0.224f;
            left[x.part] += s * (x.pan <= 64 ? 1.0f : (127 - x.pan) / 63.0f);
            right[x.part] += s * (x.pan >= 64 ? 1.0f : x.pan / 64.0f);
        }
    }
};

struct LoopTrack
{
    AudioBuffer<float> source, ready;   // ready = stretched to the project tempo
    double sourceRate = 44100, builtBpm = 0, builtRate = 0;
    int builtBeats = 0;
    std::atomic<int> beats { 8 }, playLen { 0 }, fileBpm { 0 }, start { 0 }, end { 10000 }, gain { 0 }, pitch { 0 }, pan { 0 }, reverse { 0 }, warp { 1 };   // clip editor
    void resetEdit() { start = 0; end = 10000; gain = 0; pitch = 0; pan = 0; reverse = 0; warp = 1; fileBpm = 0; playLen = 0; marks.clear(); }
    std::atomic<bool> changed { false };
    std::atomic<int> shift { 0 };   // the program's transpose (Loop Machine only), on top of the clip's own pitch
    String path;
    SpinLock* guard = nullptr;   // guards "ready"; one lock shared by all loops of the plugin

    bool load(const File& f)
    {
        AudioFormatManager fm; fm.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> r(fm.createReaderFor(f));
        if (r == nullptr || r->lengthInSamples < 2048 || r->lengthInSamples > r->sampleRate * 120) return false;
        AudioBuffer<float> b(2, (int) r->lengthInSamples);
        r->read(&b, 0, b.getNumSamples(), 0, true, true);
        source = std::move(b); sourceRate = r->sampleRate; path = f.getFullPathName();
        const double seconds = source.getNumSamples() / sourceRate;
        const double hint = bpmFromName(f);
        int n = 4;
        if (hint > 30 && hint < 300) n = jmax(1, roundToInt(seconds * hint / 60.0));
        else
        {
            while (n * 60.0 / seconds < 70 && n < 256) n *= 2;
            while (n * 60.0 / seconds >= 180 && n > 1) n /= 2;
        }
        resetEdit(); beats = n; changed = true;
        return true;
    }
    void clear()
    {
        const SpinLock::ScopedLockType l(*guard);
        source.setSize(0, 0); ready.setSize(0, 0); path.clear(); marks.clear();
    }
    // ---- warp markers: a hit at "src" (millionths of the trimmed loop) is played at beat "dst" / 1000
    struct Mark { int src, dst; };
    std::vector<Mark> marks;   // message thread only; empty = the loop is stretched evenly
    // the trimmed region, reversed / pitched, exactly n beats long when the file tempo was typed in
    AudioBuffer<float> region(double rate) const
    {
        const int total = source.getNumSamples();
        const int from = jlimit(0, total - 2, (int) ((int64) total * start.load() / 10000));
        const int to = jlimit(from + 2, total, (int) ((int64) total * end.load() / 10000));
        const bool rev = reverse.load() != 0;
        const double step = sourceRate / rate * std::pow(2.0, (pitch.load() + shift.load()) / 12.0);
        const int len = jmax(2, (int) ((to - from) / step));
        AudioBuffer<float> at(2, len);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < len; ++i)
        {
            const double x = i * step; const int k = (int) x; const float f = (float) (x - k);
            auto get = [&](int j) { j = jmin(j, to - from - 1); return source.getSample(c, rev ? to - 1 - j : from + j); };
            at.setSample(c, i, get(k) * (1 - f) + get(k + 1) * f);
        }
        if (const int own = fileBpm.load(); own > 0 && warp.load() != 0)
            at.setSize(2, jlimit(2, (int) (rate * 240), (int) std::llround(beats.load() * 600.0 / own * rate / std::pow(2.0, (pitch.load() + shift.load()) / 12.0))), true, true, false);
        return at;
    }
    double natural(const Mark& m) const { return m.src / 1.0e6 * beats.load(); }   // where the hit is without warping
    // find the hits; grid > 0 moves each one onto the nearest grid line (in beats)
    void findMarks(double grid)
    {
        if (source.getNumSamples() == 0) return;
        const double rate = builtRate > 0 ? builtRate : sourceRate;
        const auto at = region(rate);
        const int len = at.getNumSamples(), n = beats.load();
        std::vector<Mark> found;
        double nearest = 1.0e9;
        for (const int o : findOnsets(at, rate))
        {
            if (at.getMagnitude(o, jmin(len - o, (int) (0.03 * rate))) < 0.05f * at.getMagnitude(0, len)) continue;   // silence
            const Mark m { (int) std::llround(o * 1.0e6 / len), 0 };
            const double where = natural(m), to = grid > 0 ? std::round(where / grid) * grid : where;
            if (to >= n - 1.0e-6) continue;
            const Mark placed { m.src, (int) std::llround(to * 1000) };
            if (!found.empty() && placed.dst <= found.back().dst)   // two hits on one line: the closer one wins
            {
                if (std::abs(where - to) < nearest) { found.back() = placed; nearest = std::abs(where - to); }
                continue;
            }
            found.push_back(placed); nearest = std::abs(where - to);
        }
        marks = std::move(found); warp = 1; changed = true;
    }
    void moveMark(int i, double beat)   // never past its neighbours
    {
        if (i < 0 || i >= (int) marks.size()) return;
        const int lo = i > 0 ? marks[(size_t) i - 1].dst + 20 : 0;
        const int hi = i + 1 < (int) marks.size() ? marks[(size_t) i + 1].dst - 20 : beats.load() * 1000 - 20;
        marks[(size_t) i].dst = jlimit(lo, jmax(lo, hi), (int) std::llround(beat * 1000)); changed = true;
    }
    String saveMarks() const { StringArray v; for (auto& m : marks) v.add(String(m.src) + ":" + String(m.dst)); return v.joinIntoString(" "); }
    void restoreMarks(const String& text)
    {
        marks.clear();
        for (auto& t : StringArray::fromTokens(text, false))
            marks.push_back({ t.upToFirstOccurrenceOf(":", false, false).getIntValue(), t.fromFirstOccurrenceOf(":", false, false).getIntValue() });
        changed = true;
    }
    // every piece between two markers gets its own stretch, so each hit lands exactly on its beat
    AudioBuffer<float> warped(const AudioBuffer<float>& at, int outLen, double rate) const
    {
        const int len = at.getNumSamples(), n = beats.load();
        std::vector<std::pair<int, int>> points;
        if (marks.front().dst > 0) points.push_back({ 0, 0 });
        for (auto& m : marks)
        {
            const int in = (int) (m.src * (double) len / 1.0e6), to = (int) std::llround(m.dst / 1000.0 / n * outLen);
            if (in < len && to < outLen && (points.empty() || (in > points.back().first && to > points.back().second))) points.push_back({ in, to });
        }
        points.push_back({ len, outLen });
        AudioBuffer<float> out(2, outLen); out.clear();
        for (size_t k = 0; k + 1 < points.size(); ++k)
        {
            const int a = points[k].first, b = points[k + 1].first, oa = points[k].second, ob = points[k + 1].second;
            if (b <= a || ob <= oa) continue;
            AudioBuffer<float> piece(2, b - a);
            for (int c = 0; c < 2; ++c) piece.copyFrom(c, 0, at, c, a, b - a);
            const auto done = timeStretch(piece, ob - oa, rate, false);
            for (int c = 0; c < 2; ++c) out.copyFrom(c, oa, done, c, 0, ob - oa);
        }
        return out;
    }
    void update(double bpm, double rate)   // message thread
    {
        if (source.getNumSamples() == 0 || bpm <= 0) return;
        const int n = beats.load();
        if (!changed.exchange(false) && std::abs(bpm - builtBpm) < 0.05 && rate == builtRate && n == builtBeats) return;
        builtBpm = bpm; builtRate = rate; builtBeats = n;
        auto at = region(rate);
        if (const int s = shift.load(); s != 0 && warp.load() == 0)   // unwarped clip: the transpose must not change its speed
            at = timeStretch(at, jlimit(16, (int) (rate * 240), (int) std::llround(at.getNumSamples() * std::pow(2.0, s / 12.0))), rate, false);
        const int outLen = jlimit(2048, (int) (rate * 240), (int) std::llround(n * 60.0 / bpm * rate));
        AudioBuffer<float> out;
        if (warp.load() == 0)   // original speed inside the loop length
        {
            out.setSize(2, outLen); out.clear();
            for (int c = 0; c < 2; ++c) out.copyFrom(c, 0, at, c, 0, jmin(at.getNumSamples(), outLen));
        }
        else out = marks.empty() ? timeStretch(at, outLen, rate, true) : warped(at, outLen, rate);
        out.applyGain(Decibels::decibelsToGain(gain.load() / 10.0f));
        const float side = pan.load() / 100.0f;   // -100 = left, 100 = right
        out.applyGain(0, 0, outLen, jmin(1.0f, 1.0f - side)); out.applyGain(1, 0, outLen, jmin(1.0f, 1.0f + side));
        const SpinLock::ScopedLockType l(*guard);
        std::swap(ready, out);
    }
};
