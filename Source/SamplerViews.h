// One octave of scale keys: a click steps natural -> koron (quarter down) -> sori (quarter up)
struct ScaleKeys : Component, Timer, SettableTooltipClient
{
    Arp& a;
    ScaleKeys(Arp& p) : a(p) { setTooltip("Quarter tones: click = koron, sori, natural. Right-click = all natural."); startTimerHz(10); }
    void timerCallback() override { repaint(); }
    Rectangle<float> key(int pc) const
    {
        static const float at[] = { 0, 0.65f, 1, 1.65f, 2, 3, 3.65f, 4, 4.65f, 5, 5.65f, 6 };
        const bool black = isBlack(pc);
        const float w = getWidth() / 7.0f;
        return { at[pc] * w, 0.0f, black ? w * 0.7f : w - 1.0f, black ? getHeight() * 0.56f : (float) getHeight() };
    }
    static bool isBlack(int pc) { return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10; }
    void paint(Graphics& g) override
    {
        static const char* n[] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
        for (int pass = 0; pass < 2; ++pass)
            for (int pc = 0; pc < 12; ++pc)
            {
                if (isBlack(pc) != (pass == 1)) continue;
                const auto r = key(pc); const int c = a.synth.scale[pc].load();
                g.setColour(c < 0 ? Colour(0xffffc53d) : c > 0 ? Colour(0xff38d6cc) : isBlack(pc) ? Colour(0xff15171b) : Colour(0xffd9dbe0));
                g.fillRoundedRectangle(r, 3.0f);
                g.setColour(Colours::black); g.drawRoundedRectangle(r, 3.0f, 1.0f);
                g.setColour(c != 0 || !isBlack(pc) ? Colours::black : Colours::white.withAlpha(0.7f)); g.setFont(uiFont(9.0f, true));
                auto t = r.toNearestInt();
                g.drawText(n[pc], t.removeFromBottom(12), Justification::centred);
                if (c != 0) g.drawText(c < 0 ? "-1/4" : "+1/4", t.removeFromBottom(11).expanded(3, 0), Justification::centred);
            }
    }
    void mouseDown(const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu()) { for (auto& s : a.synth.scale) s = 0; repaint(); return; }
        int hit = -1;
        for (int pc = 0; pc < 12; ++pc) if (key(pc).contains(e.position) && (hit < 0 || isBlack(pc))) hit = pc;
        if (hit < 0) return;
        auto& s = a.synth.scale[hit];
        s = s.load() == 0 ? -50 : s.load() < 0 ? 50 : 0;
        a.audition(P_SOLO, 60 + hit, 100, 0, 350);
        repaint();
    }
};

struct SamplerPage : Component, Timer, FileDragAndDropTarget
{
    static constexpr int N = 6;
    Arp& a;
    const int parts[N] = { P_ARP, P_GTR, P_CHORD, P_BASS, P_SOLO, P_ROLL };
    TextButton back { "Back" }, load { "Load samples" }, clear { "Clear" }, loop { "Sustain loop" }, use { "Use sampler" }, tab[N];
    Slider knob[5];
    std::unique_ptr<FileChooser> chooser;
    std::function<void()> onBack;
    int part = P_ARP;
    SamplerPage(Arp& p) : a(p)
    {
        for (Component* c : std::initializer_list<Component*> { &back, &load, &clear, &loop, &use }) addAndMakeVisible(c);
        for (int i = 0; i < N; ++i)
        {
            tab[i].setButtonText(partName[parts[i]]); addAndMakeVisible(tab[i]);
            tab[i].onClick = [this, i] { part = parts[i]; sync(); };
        }
        const int lo[] = { 0, 0, 5, -24, 5 }, hi[] = { 100, 2000, 4000, 24, 100 };
        for (int k = 0; k < 5; ++k)
        {
            knob[k].setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
            knob[k].setTextBoxStyle(Slider::TextBoxBelow, false, 80, 18);
            knob[k].setRange(lo[k], hi[k], 1); addAndMakeVisible(knob[k]);
            knob[k].onValueChange = [this, k] { *value(k) = (int) knob[k].getValue(); };
        }
        back.onClick = [this] { if (onBack) onBack(); };
        loop.onClick = [this] { current().loop = current().loop.load() ? 0 : 1; sync(); };
        clear.onClick = [this] { current().load({}); sync(); };
        use.onClick = [this] { if (hasVst()) a.removeInstrument(host()); a.pSynth[part] = true; sync(); };
        load.onClick = [this]
        {
            chooser = std::make_unique<FileChooser>("Samples for " + String(partName[part]) + " (note in the file name, e.g. Oud C3.wav)", File(), "*.wav;*.aif;*.aiff;*.mp3;*.flac");
            chooser->launchAsync(FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems,
                [this, to = part](const FileChooser& fc)
                {
                    StringArray paths; for (auto& f : fc.getResults()) paths.add(f.getFullPathName());
                    if (!paths.isEmpty()) take(to, paths);
                });
        };
        startTimerHz(10); sync();
    }
    Sampler& current() { return a.synth.smp[part]; }
    std::atomic<int>* value(int k) { auto& s = current(); std::atomic<int>* v[] = { &s.vol, &s.attack, &s.release, &s.tune, &s.cutoff }; return v[k]; }
    int host() const { return part == P_SOLO ? Arp::leadHost(a.leadSlot.load()) : part; }
    bool hasVst() const { return a.host[host()].inst != nullptr; }
    void take(int to, const StringArray& paths) { a.synth.smp[to].load(paths); if (a.synth.smp[to].set != nullptr) a.pSynth[to] = true; part = to; sync(); }
    bool isInterestedInFileDrag(const StringArray&) override { return true; }
    void filesDropped(const StringArray& f, int, int) override { take(part, f); }
    void sync()
    {
        for (int i = 0; i < N; ++i) tab[i].setToggleState(parts[i] == part, dontSendNotification);
        for (int k = 0; k < 5; ++k) if (!knob[k].isMouseButtonDown()) knob[k].setValue(value(k)->load(), dontSendNotification);
        loop.setToggleState(current().loop.load() != 0, dontSendNotification);
        use.setToggleState(a.pSynth[part].load() && !hasVst(), dontSendNotification);
        use.setButtonText(hasVst() ? "Replace VST with sampler" : "Use sampler");
        repaint();
    }
    void timerCallback() override { if (isVisible()) sync(); }
    Rectangle<int> map() const { return { 20, 100, getWidth() - 40, jlimit(120, 260, getHeight() - 290) }; }
    void resized() override
    {
        back.setBounds(8, 6, 110, 28);
        const int w = jmin(140, (getWidth() - 40) / N);
        for (int i = 0; i < N; ++i) tab[i].setBounds(20 + i * w, 48, w - 6, 30);
        const int y = map().getBottom() + 12;
        load.setBounds(20, y, 140, 30); clear.setBounds(166, y, 80, 30); loop.setBounds(252, y, 120, 30); use.setBounds(378, y, 200, 30);
        for (int k = 0; k < 5; ++k) knob[k].setBounds(20 + k * 110, y + 62, 100, 86);
    }
    void paint(Graphics& g) override
    {
        g.fillAll(bg);
        g.setColour(noteCol); g.setFont(displayFont(22.0f)); g.drawText("SAMPLER", 130, 6, 200, 28, Justification::centredLeft);
        const auto r = map(); const Colour hue(partHue[part]);
        g.setColour(panel); g.fillRoundedRectangle(r.toFloat(), 6.0f);
        const auto set = current().set;
        if (set == nullptr)
        {
            g.setColour(dim); g.setFont(uiFont(14.0f));
            g.drawText("Drop samples here, or press Load samples. Several files make a multisample.", r, Justification::centred);
        }
        else
        {
            // which keys each file plays: nearest root note wins
            const float kw = r.getWidth() / 128.0f;
            for (int n = 0; n < 128; ++n)
            {
                const auto* z = set->nearest(n);
                const int idx = (int) (z - set->zones.data());
                g.setColour(hue.withAlpha(z->root == n ? 1.0f : idx % 2 ? 0.45f : 0.25f));
                g.fillRect(r.getX() + n * kw, (float) r.getBottom() - 34, kw - 0.5f, 26.0f);
            }
            const auto& z = set->zones.front(); const int len = z.audio.getNumSamples();
            const auto wave = r.reduced(10).withTrimmedBottom(36).withTrimmedTop(18);
            g.setColour(hue);
            for (int x = 0; x < wave.getWidth(); ++x)
            {
                const int from = (int) ((int64) x * len / wave.getWidth());
                const float m = z.audio.getMagnitude(0, from, jmax(1, jmin(len - from, len / wave.getWidth()))) * wave.getHeight() * 0.5f;
                g.drawVerticalLine(wave.getX() + x, wave.getCentreY() - m, wave.getCentreY() + m + 1);
            }
            g.setColour(text); g.setFont(uiFont(12.0f));
            g.drawText(String((int) set->zones.size()) + " sample(s)  -  " + z.name + "  (root " + MidiMessage::getMidiNoteName(z.root, true, true, 3) + ")", r.reduced(10, 6), Justification::topLeft);
        }
        static const char* names[] = { "VOLUME", "ATTACK ms", "RELEASE ms", "TUNE st", "CUTOFF" };
        g.setColour(dim); g.setFont(uiFont(11.0f, true));
        for (int k = 0; k < 5; ++k) g.drawText(names[k], knob[k].getX(), knob[k].getY() - 14, knob[k].getWidth(), 12, Justification::centred);
    }
    void mouseDown(const MouseEvent& e) override   // click the key map to hear a note
    {
        const auto r = map();
        if (r.contains(e.getPosition()) && e.y > r.getBottom() - 34) a.audition(part, (e.x - r.getX()) * 128 / r.getWidth(), 100, 0, 600);
    }
};
