#pragma once

#include <atomic>
#include <memory>

#include <QThread>

#include "audio_analyzer.h"
#include "Mailbox.h"
#include "Commons.h"

#ifdef _WIN32
#include "windows_capture.h"
#else
#include "linux_capture.h"
#endif

class AudioWorker : public QThread
{
	Q_OBJECT
public:
	AudioWorker(LatestOnlyMailbox<rgbAnalysisResult>* mailbox)
#ifdef _WIN32
		: m_audioAnalyzer(std::make_unique<WindowsCapture>())
#else
		: m_audioAnalyzer(std::make_unique<LinuxCapture>())
#endif
		, m_mailbox(mailbox)
	{
	}
	// A QThread that is destroyed while running aborts the process, so wait for it here.
	~AudioWorker() override
	{
		stop();
		wait();
	}
	void stop();
	void setAnalyzerColorPlatte(rgbAnalysisResult);

protected:
	void run() override;

private:
	std::atomic<bool> m_isRunning{false};

	AudioAnalyzer m_audioAnalyzer;
	LatestOnlyMailbox<rgbAnalysisResult>* m_mailbox;
	std::chrono::steady_clock::time_point m_colorPaletteUpdateTime = std::chrono::steady_clock::now();
};
