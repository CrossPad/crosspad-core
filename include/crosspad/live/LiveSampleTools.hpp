// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file LiveSampleTools.hpp
 * @brief The Recorder's and the Slicer's tools on a computer that shows a
 *        CrossPad: files are read here, takes, previews and new files are the
 *        CrossPad's (LiveSongEngine.hpp says how that works).
 */

#include "crosspad/live/Asked.hpp"
#include "crosspad/sampletools/ISampleTools.hpp"

#include <atomic>

namespace crosspad::live {

class LiveSampleTools final : public ISampleTools {
public:
    LiveSampleTools(ISampleTools& inner, const BoardModel& board) : in_(inner), b_(board) {}

    bool selectInput(RecInput i) override { if (!on()) return in_.selectInput(i); input_ = i; return true; }
    RecInput input() const override { return on() ? input_ : in_.input(); }
    bool inputAvailable(RecInput i) const override
    {
        if (!on()) return in_.inputAvailable(i);
        return i != RecInput::Usb || b_.device().usb == (uint8_t)UsbProfile::MidiAudio;
    }
    void peaks(float& l, float& r) override { if (on()) l = r = 0.0f; else in_.peaks(l, r); }
    bool startRecording() override { return on() || in_.startRecording(); }
    bool startRecordingWithSong(uint32_t bar) override { return on() || in_.startRecordingWithSong(bar); }
    bool startRecordingWithSong(uint32_t bar, uint8_t beats) override { return on() || in_.startRecordingWithSong(bar, beats); }
    void stopRecording() override { if (!on()) in_.stopRecording(); }
    RecStatus recStatus() override
    {
        if (!on()) return in_.recStatus();
        const Work w = b_.work();
        RecStatus s;
        s.recording = w.recording; s.waiting = w.recWaiting; s.withSong = w.recWithSong;
        s.frames = w.recFrames; s.sampleRate = w.recRate; s.fromBar = w.recFromBar;
        if (!w.subject.empty() && w.subject[0] == '/') s.file = in_.cardRoot() + w.subject;
        return s;
    }
    void releaseInput() override { if (!on()) in_.releaseInput(); }

    bool requestRecordings() override { return here(in_.requestRecordings()); }
    std::vector<std::string> recordings() override { return in_.recordings(); }
    bool requestOverview(const std::string& f, uint32_t s, uint32_t e, uint16_t c) override { return here(in_.requestOverview(f, s, e, c)); }
    WaveOverview overview() override { return in_.overview(); }
    bool requestFolder(const std::string& d) override { return here(in_.requestFolder(d)); }
    CardFolder folder() override { return in_.folder(); }
    std::string cardRoot() const override { return in_.cardRoot(); }
    bool requestSnapped(const std::string& f, const std::vector<uint32_t>& s) override { return here(in_.requestSnapped(f, s)); }
    std::vector<uint32_t> snapped() override { return in_.snapped(); }

    bool requestSaveRegion(const std::string& f, uint32_t s, uint32_t e) override { return on() ? there() : in_.requestSaveRegion(f, s, e); }
    bool requestExportKit(const SliceKit& k) override { return on() ? there() : in_.requestExportKit(k); }
    bool requestRendered(const std::string& f, const std::string& o, const SampleFx& x) override { return on() ? there() : in_.requestRendered(f, o, x); }
    bool requestNormalized(const std::string& f, const std::string& o, float p) override { return on() ? there() : in_.requestNormalized(f, o, p); }

    ToolJob job() const override
    {
        if (!theirs()) return in_.job();
        return asked_.pending() ? ToolJob::Busy : (ToolJob)b_.work().tool;
    }
    std::string jobResult() override
    {
        if (!theirs()) return in_.jobResult();
        const std::string r = b_.work().result;
        return !r.empty() && r[0] == '/' ? in_.cardRoot() + r : r;
    }
    uint8_t jobProgress() const override { return theirs() ? b_.work().toolPct : in_.jobProgress(); }

    bool preview(const std::string& f, uint32_t s, uint32_t e, bool l) override { return on() || in_.preview(f, s, e, l); }
    bool previewAs(const std::string& f, uint32_t s, uint32_t e, bool l, const PreviewSound& p) override { return on() || in_.previewAs(f, s, e, l, p); }
    void stopPreview() override { if (!on()) in_.stopPreview(); }
    bool previewing() const override { return on() ? b_.work().previewing : in_.previewing(); }
    uint32_t previewFrame() const override { return on() ? b_.work().previewFrame : in_.previewFrame(); }
    void setHandoff(const std::string& f, uint32_t s, uint32_t e) override { in_.setHandoff(f, s, e); }
    bool takeHandoff(std::string& f, uint32_t& s, uint32_t& e) override { return in_.takeHandoff(f, s, e); }

private:
    bool on() const { return b_.live(); }
    /// The job asked for last is the CrossPad's.
    bool theirs() const { return on() && theirs_.load(); }
    bool here(bool taken) { if (taken) theirs_.store(false); return taken; }
    bool there() { asked_.now(); theirs_.store(true); return true; }

    ISampleTools& in_;
    const BoardModel& b_;
    RecInput input_{};
    std::atomic<bool> theirs_{false};
    Asked asked_{b_};
};

} // namespace crosspad::live
