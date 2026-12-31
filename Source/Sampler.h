// Built-in sampler: one instrument per pitched part, played by the internal synth's voices.
struct SampleSet
{
    struct Zone { AudioBuffer<float> audio; double rate = 44100; int root = 60; String name; };   // mono
    std::vector<Zone> zones;
    const Zone* nearest(int note) const
    {
        const Zone* best = nullptr;
        for (auto& z : zones) if (best == nullptr || std::abs(z.root - note) < std::abs(best->root - note)) best = &z;
        return best;
    }
};

struct Sampler
{
    std::atomic<int> vol { 80 }, attack { 2 }, release { 150 }, tune { 0 }, cutoff { 100 }, loop { 0 };
    StringArray files;   // message thread
    SpinLock lock;
    std::shared_ptr<const SampleSet> set;
    std::vector<std::shared_ptr<const SampleSet>> keep;   // so that the audio thread never frees a sample

    std::shared_ptr<const SampleSet> get() { const SpinLock::ScopedTryLockType l(lock); return l.isLocked() ? set : nullptr; }
    static int rootFromName(const String& n)   // "Oud_C3", "ney F#2"; middle C = C3; no note in the name = C3
    {
        for (int i = n.length() - 2; i >= 0; --i)
        {
            const int letter = String("C D EF G A B").indexOfChar(CharacterFunctions::toUpperCase(n[i]));
            if (letter < 0 || n[i] == ' ' || (i > 0 && CharacterFunctions::isLetter(n[i - 1]))) continue;
            int k = i + 1, acc = 0;
            if (n[k] == '#') { acc = 1; ++k; } else if (n[k] == 'b') { acc = -1; ++k; }
            const bool minus = n[k] == '-'; if (minus) ++k;
            if (!CharacterFunctions::isDigit(n[k]) || CharacterFunctions::isDigit(n[k + 1])) continue;
            const int octave = (int) (n[k] - '0') * (minus ? -1 : 1);
            return jlimit(0, 127, (octave + 2) * 12 + letter + acc);
        }
        return 60;
    }
    void load(const StringArray& paths)
    {
        AudioFormatManager fm; fm.registerBasicFormats();
        auto next = std::make_shared<SampleSet>();
        for (auto& p : paths)
        {
            std::unique_ptr<AudioFormatReader> r(fm.createReaderFor(File(p)));
            if (r == nullptr || r->lengthInSamples < 64 || r->lengthInSamples > r->sampleRate * 30) continue;
            const int len = (int) r->lengthInSamples;
            AudioBuffer<float> b(2, len); r->read(&b, 0, len, 0, true, true);
            SampleSet::Zone z; z.rate = r->sampleRate; z.name = File(p).getFileNameWithoutExtension(); z.root = rootFromName(z.name);
            z.audio.setSize(1, len); z.audio.clear();
            z.audio.addFrom(0, 0, b, 0, 0, len, 0.5f); z.audio.addFrom(0, 0, b, 1, 0, len, 0.5f);
            next->zones.push_back(std::move(z));
        }
        files = paths;   // a file that is missing today stays in the project
        std::shared_ptr<const SampleSet> made = next->zones.empty() ? nullptr : next;
        keep.erase(std::remove_if(keep.begin(), keep.end(), [](const auto& s) { return s.use_count() == 1; }), keep.end());
        if (made != nullptr) keep.push_back(made);
        const SpinLock::ScopedLockType l(lock); set = made;
    }
    String save() const { return String(vol.load()) + " " + String(attack.load()) + " " + String(release.load()) + " " + String(tune.load()) + " " + String(cutoff.load()) + " " + String(loop.load()); }
    void restore(const String& text)
    {
        std::atomic<int>* v[] = { &vol, &attack, &release, &tune, &cutoff, &loop };
        const int def[] = { 80, 2, 150, 0, 100, 0 };
        const auto t = StringArray::fromTokens(text, false);
        for (int i = 0; i < 6; ++i) *v[i] = i < t.size() ? t[i].getIntValue() : def[i];
    }
};
