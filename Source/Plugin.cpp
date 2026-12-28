#include <juce_audio_utils/juce_audio_utils.h>
using namespace juce;
using APVTS = AudioProcessorValueTreeState;

static APVTS::ParameterLayout makeLayout()
{
    APVTS::ParameterLayout l;
    auto choice = [&](const char* id, const char* n, StringArray c, int d) { l.add(std::make_unique<AudioParameterChoice>(ParameterID{id,1}, n, c, d)); };
    auto knob = [&](const char* id, const char* n, float a, float b, float d) { l.add(std::make_unique<AudioParameterFloat>(ParameterID{id,1}, n, NormalisableRange<float>(a,b,0.01f), d)); };
    auto toggle = [&](const char* id, const char* n, bool d) { l.add(std::make_unique<AudioParameterBool>(ParameterID{id,1}, n, d)); };
    choice("mode","Mode",{"Reverse","Stutters"},0);
    choice("length","Length",{"1/4 bar","1/2 bar","1 bar","2 bars"},1);
    choice("slice","Slice",{"1/8","1/16","1/32"},1);
    choice("rate","Tremolo rate",{"1/4","1/8","1/16","1/32"},2);
    knob("size","Size",0,1,0.7f); knob("tone","Tone",-1,1,0); knob("width","Width",0,2,1.4f);
    knob("depth","Depth",0,1,0.75f); knob("out","Output dB",-24,12,0);
    toggle("trem","Tremolo",false); toggle("lowcut","Low cut",true); toggle("build","Build up",true);
    return l;
}

class Sttuverb : public AudioProcessor, private Timer
{
public:
    enum State { idle, armed, recording, done };
    std::atomic<int> state{idle}, playPos{-1};
    std::atomic<bool> stopReq{false};
    std::atomic<double> bpm{120.0}, barQuarters{4.0};
    APVTS params{*this, nullptr, "STATE", makeLayout()};
    AudioBuffer<float> fx, preview;      // fx: message thread only

    Sttuverb() : AudioProcessor(BusesProperties().withInput("In", AudioChannelSet::stereo(), true)
                                                 .withOutput("Out", AudioChannelSet::stereo(), true)) { startTimerHz(20); }
    float p(const char* id) const { return params.getRawParameterValue(id)->load(); }

    void prepareToPlay(double rate, int) override
    {
        playPos = -1; state = idle;
        if (rate != sr) { const SpinLock::ScopedLockType sl(lock); take.setSize(0,0); fx.setSize(0,0); preview.setSize(0,0); }
        sr = rate;
        capture.setSize(2, (int)(sr * 20.0));
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& b) const override
    {
        auto in = b.getMainInputChannelSet();
        return in == b.getMainOutputChannelSet() && (in == AudioChannelSet::mono() || in == AudioChannelSet::stereo());
    }

    void record() { playPos = -1; stopReq = false; state = armed; }
    void play()
    {
        if (playPos >= 0) { playPos = -1; return; }
        if (fx.getNumSamples() > 0) playPos = 0;
    }

    void processBlock(AudioBuffer<float>& buf, MidiBuffer&) override
    {
        ScopedNoDenormals nd;
        if (auto* ph = getPlayHead())
            if (auto pos = ph->getPosition())
            {
                if (auto b = pos->getBpm()) bpm = *b;
                if (auto t = pos->getTimeSignature()) barQuarters = t->numerator * 4.0 / t->denominator;
            }
        const int n = buf.getNumSamples(), ch = buf.getNumChannels();
        if (ch == 0) return;

        if (state == armed && buf.getMagnitude(0, n) > 0.01f) { written = 0; silent = 0; lastLoud = 0; state = recording; }
        if (state == recording)
        {
            const int count = jmin(n, capture.getNumSamples() - written);
            for (int c = 0; c < 2; ++c) capture.copyFrom(c, written, buf, jmin(c, ch - 1), 0, count);
            written += count;
            if (buf.getMagnitude(0, n) > 0.01f) { silent = 0; lastLoud = written; } else silent += n;
            if (silent > (int)(sr * 1.5) || written >= capture.getNumSamples() || stopReq) state = done;
        }
        else if (stopReq) state.compare_exchange_strong(expectedArmed = armed, idle);

        const SpinLock::ScopedTryLockType sl(lock);
        int pos = playPos;
        if (sl.isLocked() && pos >= 0)
        {
            buf.clear();
            const int count = jmin(n, preview.getNumSamples() - pos);
            for (int c = 0; c < ch && count > 0; ++c) buf.copyFrom(c, 0, preview, jmin(c, 1), pos, count);
            playPos.compare_exchange_strong(pos, pos + n < preview.getNumSamples() ? pos + n : -1);
        }
    }

    File exportWav()
    {
        if (fx.getNumSamples() == 0) return {};
        auto dir = File::getSpecialLocation(File::userDocumentsDirectory).getChildFile("Blacks Sttuverb");
        dir.createDirectory();
        auto file = dir.getNonexistentChildFile("Sttuverb " + Time::getCurrentTime().formatted("%Y%m%d-%H%M%S"), ".wav");
        auto stream = file.createOutputStream();
        if (stream == nullptr) return {};
        std::unique_ptr<AudioFormatWriter> w(WavAudioFormat().createWriterFor(stream.get(), sr, 2, 24, {}, 0));
        if (w == nullptr) return {};
        stream.release();
        w->writeFromAudioSampleBuffer(fx, 0, fx.getNumSamples());
        return file;
    }

    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const String getName() const override { return "Blacks Sttuverb"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String&) override {}
    void getStateInformation(MemoryBlock& d) override { if (auto x = params.copyState().createXml()) copyXmlToBinary(*x, d); }
    void setStateInformation(const void* d, int s) override { if (auto x = getXmlFromBinary(d, s)) params.replaceState(ValueTree::fromXml(*x)); }

private:
    AudioBuffer<float> capture, take;
    SpinLock lock;
    double sr = 0;
    int written = 0, silent = 0, lastLoud = 0, expectedArmed = armed;
    std::vector<float> last;

    void timerCallback() override
    {
        bool fresh = false;
        if (state == done)
        {
            const int len = jmin(written, lastLoud + (int)(sr * 0.05));
            take.setSize(2, len);
            for (int c = 0; c < 2; ++c) take.copyFrom(c, 0, capture, c, 0, len);
            state = idle; fresh = true;
        }
        std::vector<float> now { (float)bpm.load(), (float)barQuarters.load() };
        for (auto* id : {"mode","length","slice","rate","size","tone","width","depth","out","trem","lowcut","build"}) now.push_back(p(id));
        if (take.getNumSamples() > 0 && (fresh || now != last)) { last = now; render(); }
    }

    void render()
    {
        const int N = take.getNumSamples();
        const double quarter = sr * 60.0 / bpm.load();
        const float bars[] { 0.25f, 0.5f, 1.0f, 2.0f };
        const int L = jmax(64, (int)(quarter * barQuarters.load() * bars[(int)p("length")]));
        AudioBuffer<float> out(2, L); out.clear();

        if (p("mode") < 0.5f)   // reverse: reverb the reversed vocal, then flip its tail
        {
            AudioBuffer<float> r(2, N + L); r.clear();
            for (int c = 0; c < 2; ++c) { r.copyFrom(c, 0, take, c, 0, N); r.reverse(c, 0, N); }
            Reverb verb; verb.setSampleRate(sr);
            verb.setParameters({ p("size"), 0.4f, 1.0f, 0.0f, 1.0f, 0.0f });
            verb.processStereo(r.getWritePointer(0), r.getWritePointer(1), N + L);
            for (int c = 0; c < 2; ++c) { out.copyFrom(c, 0, r, c, N, L); out.reverse(c, 0, L); }
        }
        else                    // stutters: repeat the start of the vocal
        {
            const float divs[] { 0.5f, 0.25f, 0.125f };
            const int base = jmax(64, (int)(quarter * divs[(int)p("slice")]));
            const bool build = p("build") > 0.5f;
            const int fade = jmax(1, (int)(sr * 0.003));
            for (int start = 0; start < L;)
            {
                const float t = (float)start / L;
                const int len = build ? jmax(32, base / (t >= 0.75f ? 4 : t >= 0.5f ? 2 : 1)) : base;
                const int count = jmin(len, L - start);
                const float level = build ? 0.35f + 0.65f * t : 1.0f;
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < jmin(count, N); ++i)
                        out.setSample(c, start + i, take.getSample(c, i) * level * jmin(1.0f, (float)i / fade, (float)(count - i) / fade));
                start += count;
            }
        }

        const float tone = p("tone"), width = p("width");
        const double top = sr * 0.45;
        for (int c = 0; c < 2; ++c)
        {
            auto filter = [&](IIRCoefficients k) { IIRFilter f; f.setCoefficients(k); f.processSamples(out.getWritePointer(c), L); };
            if (p("lowcut") > 0.5f) filter(IIRCoefficients::makeHighPass(sr, 180.0));
            if (tone < -0.01f) filter(IIRCoefficients::makeLowPass(sr, jmin(top, 18000.0 * std::pow(0.05, -tone))));
            if (tone > 0.01f) filter(IIRCoefficients::makeHighShelf(sr, 3000.0, 0.707, Decibels::decibelsToGain(tone * 12.0f)));
        }
        const double rates[] { 1.0, 0.5, 0.25, 0.125 };
        const double period = quarter * rates[(int)p("rate")];
        for (int i = 0; i < L; ++i)
        {
            const float mid = 0.5f * (out.getSample(0,i) + out.getSample(1,i));
            const float side = 0.5f * (out.getSample(0,i) - out.getSample(1,i)) * width;
            float g = 1.0f;
            if (p("trem") > 0.5f) g = 1.0f - p("depth") * 0.5f * (1.0f - (float)std::cos(MathConstants<double>::twoPi * (L - i) / period));
            out.setSample(0, i, (mid + side) * g); out.setSample(1, i, (mid - side) * g);
        }
        const float peak = out.getMagnitude(0, L);
        if (peak > 0.0001f) out.applyGain(take.getMagnitude(0, N) / peak);
        out.applyGain(Decibels::decibelsToGain(p("out")));
        const int f = jmin(L / 2, (int)(sr * 0.004));
        out.applyGainRamp(0, f, 0.0f, 1.0f); out.applyGainRamp(L - f, f, 1.0f, 0.0f);

        AudioBuffer<float> mix(2, L + N);   // preview = effect followed by the vocal
        for (int c = 0; c < 2; ++c) { mix.copyFrom(c, 0, out, c, 0, L); mix.copyFrom(c, L, take, c, 0, N); }
        const SpinLock::ScopedLockType sl(lock);
        playPos = -1; fx = std::move(out); preview = std::move(mix);
    }
};

const Colour ink(0xff000000), panel(0xff151417), bone(0xffece8df), dim(0xff77727c), rec(0xffff4b4b);

struct Look : LookAndFeel_V4
{
    Look()
    {
        setColour(TextButton::buttonColourId, panel); setColour(TextButton::buttonOnColourId, bone);
        setColour(TextButton::textColourOffId, bone); setColour(TextButton::textColourOnId, ink);
        setColour(ComboBox::backgroundColourId, panel); setColour(ComboBox::outlineColourId, Colours::transparentBlack);
        setColour(ComboBox::textColourId, bone); setColour(PopupMenu::backgroundColourId, panel);
        setColour(Slider::textBoxTextColourId, dim); setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
    }
    void drawRotarySlider(Graphics& g, int x, int y, int w, int h, float pos, float a, float b, Slider&) override
    {
        auto area = Rectangle<int>(x,y,w,h).toFloat().reduced(6);
        const float r = jmin(area.getWidth(), area.getHeight()) / 2, end = a + pos * (b - a);
        const auto c = area.getCentre();
        g.setColour(panel.brighter(0.08f)); g.fillEllipse(Rectangle<float>(r*1.6f, r*1.6f).withCentre(c));
        Path arc; arc.addCentredArc(c.x, c.y, r, r, 0, a, end, true);
        g.setColour(bone); g.strokePath(arc, PathStrokeType(2.0f));
        g.drawLine({ c.getPointOnCircumference(r*0.35f, end), c.getPointOnCircumference(r*0.72f, end) }, 2.5f);
    }
};

struct DragButton : TextButton
{
    Sttuverb& proc; bool dragging = false;
    DragButton(Sttuverb& s) : TextButton("Drag to DAW"), proc(s) {}
    void mouseDown(const MouseEvent& e) override { dragging = false; TextButton::mouseDown(e); }
    void mouseDrag(const MouseEvent& e) override
    {
        if (dragging || e.getDistanceFromDragStart() < 6) return;
        dragging = true;
        auto f = proc.exportWav();
        if (f.existsAsFile()) DragAndDropContainer::performExternalDragDropOfFiles({ f.getFullPathName() }, false, this);
    }
};

class Editor : public AudioProcessorEditor, private Timer
{
    Sttuverb& proc; Look look;
    TextButton recB{"Record"}, playB{"Preview"}; DragButton dragB{proc};
    OwnedArray<Slider> knobs; OwnedArray<ComboBox> boxes; OwnedArray<ToggleButton> toggles;
    OwnedArray<APVTS::SliderAttachment> sa; OwnedArray<APVTS::ComboBoxAttachment> ca; OwnedArray<APVTS::ButtonAttachment> ba;
public:
    Editor(Sttuverb& s) : AudioProcessorEditor(s), proc(s)
    {
        setLookAndFeel(&look);
        for (auto* id : {"size","tone","width","depth","out"})
        {
            auto* k = knobs.add(new Slider(Slider::RotaryHorizontalVerticalDrag, Slider::TextBoxBelow));
            addAndMakeVisible(k); sa.add(new APVTS::SliderAttachment(proc.params, id, *k));
        }
        for (auto* id : {"mode","length","slice","rate"})
        {
            auto* b = boxes.add(new ComboBox());
            b->addItemList(proc.params.getParameter(id)->getAllValueStrings(), 1);
            addAndMakeVisible(b); ca.add(new APVTS::ComboBoxAttachment(proc.params, id, *b));
        }
        for (auto* id : {"build","trem","lowcut"})
        {
            auto* t = toggles.add(new ToggleButton(proc.params.getParameter(id)->getName(20)));
            addAndMakeVisible(t); ba.add(new APVTS::ButtonAttachment(proc.params, id, *t));
        }
        for (auto* b : std::initializer_list<Button*>{ &recB, &playB, &dragB }) addAndMakeVisible(b);
        recB.onClick = [this] { if (proc.state == Sttuverb::idle) proc.record(); else proc.stopReq = true; };
        playB.onClick = [this] { proc.play(); };
        setSize(620, 470); startTimerHz(30);
    }
    ~Editor() override { setLookAndFeel(nullptr); }

    void resized() override
    {
        boxes[0]->setBounds(450, 18, 150, 30);
        recB.setBounds(20, 224, 190, 38); playB.setBounds(215, 224, 190, 38); dragB.setBounds(410, 224, 190, 38);
        for (int i = 0; i < 5; ++i) knobs[i]->setBounds(20 + i * 116, 280, 116, 100);
        for (int i = 1; i < 4; ++i) boxes[i]->setBounds(20 + (i-1) * 100, 422, 90, 28);
        for (int i = 0; i < 3; ++i) toggles[i]->setBounds(324 + i * 94, 422, 94, 28);
    }
    void paint(Graphics& g) override
    {
        g.fillAll(ink);
        g.setColour(bone); g.setFont(FontOptions(24.0f, Font::bold));
        g.drawText("BLACK'S STTUVERB", 20, 18, 330, 30, Justification::centredLeft);
        g.setColour(panel); g.fillRoundedRectangle(20, 62, 580, 150, 18);
        const int st = proc.state, n = proc.fx.getNumSamples();
        if (st != Sttuverb::idle || n == 0)
        {
            g.setColour(st == Sttuverb::idle ? dim : rec); g.setFont(FontOptions(16.0f));
            g.drawText(st == Sttuverb::armed ? "Waiting for your vocal..." : st == Sttuverb::recording ? "Recording" : "Press Record and play your vocal",
                       20, 62, 580, 150, Justification::centred);
        }
        else
        {
            g.setColour(bone);
            const int step = jmax(1, n / 180);
            for (int i = 0; i < 180 && i * step < n; ++i)
            {
                const float h = jmax(1.0f, jmin(1.0f, proc.fx.getMagnitude(i * step, jmin(step, n - i * step))) * 130.0f);
                g.fillRect(40.0f + i * 3.0f, 137.0f - h / 2, 1.5f, h);
            }
        }
        g.setColour(dim); g.setFont(FontOptions(13.0f));
        g.drawText(String(proc.bpm.load(), 1) + " BPM", 350, 18, 90, 30, Justification::centredRight);
        const char* names[] { "Size", "Tone", "Width", "Trem depth", "Output" };
        for (int i = 0; i < 5; ++i) g.drawText(names[i], 20 + i * 116, 382, 116, 16, Justification::centred);
        const char* combos[] { "Length", "Slice", "Trem rate" };
        for (int i = 0; i < 3; ++i) g.drawText(combos[i], 20 + i * 100, 404, 90, 16, Justification::centred);
    }
    void timerCallback() override
    {
        recB.setButtonText(proc.state == Sttuverb::idle ? "Record" : "Stop");
        recB.setColour(TextButton::buttonColourId, proc.state == Sttuverb::idle ? panel : rec);
        playB.setButtonText(proc.playPos >= 0 ? "Stop preview" : "Preview");
        repaint();
    }
};

AudioProcessorEditor* Sttuverb::createEditor() { return new Editor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Sttuverb(); }
