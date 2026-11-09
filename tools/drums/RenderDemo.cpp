// Dev tool: renders 8 bars of a few grooves through every shipped kit (sampler + drum bus) to WAV files.
// Usage: DrumDemo OUT_DIR [sampleRate]   (not part of the app; demos are not committed)
#include "Drums/DrumEngine.h"
#include "Drums/DrumLibrary.h"

#include <juce_audio_formats/juce_audio_formats.h>

int main (int argc, char** argv)
{
    const juce::File outDir (argc > 1 ? argv[1] : ".");
    outDir.createDirectory();
    const double sr = argc > 2 ? juce::String (argv[2]).getDoubleValue() : 48000.0;

    drums::DrumLibrary lib (drums::DrumLibrary::findAssetsRoot());
    if (! lib.reload())
        return 1;
    juce::WavAudioFormat wav;
    for (const auto& ki : lib.kits())
    {
        juce::String err;
        auto kitProbe = lib.loadKit (ki.id, sr, &err);
        if (kitProbe == nullptr) { std::printf ("kit %s: %s\n", ki.id.toRawUTF8(), err.toRawUTF8()); continue; }
        for (const char* grooveId : { "rock-drive16", "blues-chicago", "jazz-medium-swing", "rock-halftime" })
        {
            auto g = lib.loadGroove (grooveId);
            if (g == nullptr) continue;
            drums::DrumEngine eng;
            eng.prepare (sr, 512);
            eng.publishKit (lib.loadKit (ki.id, sr));
            eng.publishGroove (std::make_unique<drums::Groove> (*g));
            eng.control().level.store (0.7f);
            eng.control().requestStart (drums::StartKind::Immediate);
            eng.control().fillEvery.store (4);
            drums::BlockInfo info;
            info.beatsPerBar = g->beatsPerBar;
            info.barSamples = (int64_t) std::llround (60.0 / g->bpm * g->beatsPerBar * sr);
            const int64_t total = info.barSamples * 8 + (int64_t) (2.5 * sr);   // 8 bars + the tail
            juce::AudioBuffer<float> buf (2, (int) total);
            buf.clear();
            for (int64_t pos = 0; pos < total; pos += 512)
            {
                const int n = (int) std::min<int64_t> (512, total - pos);
                if (pos >= info.barSamples * 8)
                    eng.control().requestStop();
                float* outs[2] = { buf.getWritePointer (0, (int) pos), buf.getWritePointer (1, (int) pos) };
                eng.prepareBlock (info, n);
                eng.render (outs, 2, n);
            }
            const auto f = outDir.getChildFile (ki.id + "_" + grooveId + ".wav");
            f.deleteFile();
            std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (f), sr, 2, 24, {}, 0));
            if (w != nullptr)
                w->writeFromAudioSampleBuffer (buf, 0, buf.getNumSamples());
            std::printf ("wrote %s\n", f.getFullPathName().toRawUTF8());
        }
    }
    return 0;
}
