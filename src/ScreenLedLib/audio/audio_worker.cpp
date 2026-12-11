#include "audio_worker.h"

#include <chrono>
#include <utility>

namespace {

// All segments off. Sent when there is no audio backend so the strip does not
// freeze on the last colors.
rgbAnalysisResult blackFrame(int segments)
{
    rgbAnalysisResult r;
    r.rgb_values.assign(static_cast<std::size_t>(segments), rgbValue{});
    r.source_ss_timestamp = std::chrono::steady_clock::now();
    return r;
}

} // namespace

void AudioWorker::stop()
{
    requestInterruption(); // run() checks this; every blocking call inside it is <= 50 ms
}

void AudioWorker::run()
{
    using namespace std::chrono_literals;
    m_isRunning = true;

    rgbAnalysisResult frame;
    while (!isInterruptionRequested()) {
        // start() runs on this thread on purpose: WASAPI/COM objects must live on the thread that uses them.
        if (!m_audioAnalyzer.start()) {
            m_mailbox->put(blackFrame(20));
            QThread::msleep(500);
            continue;
        }

        while (!isInterruptionRequested()) {
            if (m_audioAnalyzer.nextFrame(frame, 50ms)) {
                m_mailbox->put(frame);
            } else if (m_audioAnalyzer.failed()) {
                break; // capture gave up; tear down and start again
            }
        }

        m_audioAnalyzer.stop();
    }

    m_isRunning = false;
}

void AudioWorker::setAnalyzerColorPlatte(rgbAnalysisResult res)
{
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(
        now - m_colorPaletteUpdateTime).count() > 1000)
    {
        m_audioAnalyzer.updateColorPalette(res);
        m_colorPaletteUpdateTime = now;
    }
}