#pragma once

#include <qthread.h>
#include "AudioAnalyzer.h"
#ifdef _WIN32
#include "WindowsCapture.h"
#else
#include "LinuxCapture.h"
#endif
#include <atomic>
#include <memory>
#include "../Mailbox.h"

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
	~AudioWorker() { };
	void stop();

protected:
	void run() override;

private:
	std::atomic<bool> m_isRunning{false};

	AudioAnalyzer m_audioAnalyzer;
	LatestOnlyMailbox<rgbAnalysisResult>* m_mailbox;
};