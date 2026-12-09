#include "AudioWorker.h"
#include <chrono>
#include "../Log.h"

void AudioWorker::run()
{
	m_isRunning = true;
	m_audioAnalyzer.start();
	AudioAnalyzer::Settings settings;
	std::vector<rgbValue> res(NUM_LED_SEGMENTS, rgbValue{});
	auto next = std::chrono::steady_clock::now();

	while (m_isRunning)
	{
		const auto now = std::chrono::steady_clock::now();
		res = m_audioAnalyzer.analyze(settings);

		const std::string error = m_audioAnalyzer.error();
		if (!error.empty()) {
			LIB_ERROR() << "AUDIO ANALYZER ERROR: " << error;
			stop();
		}

		rgbAnalysisResult analRes{ res, std::chrono::steady_clock::now() }; // TODO: the timestamp should be the actual audio ts, not whatever the time is here
		m_mailbox->put(analRes);

		next += std::chrono::microseconds(16667);
		if (next < now) next = now;
		std::this_thread::sleep_until(next);
	}
}

void AudioWorker::stop()
{
	m_isRunning = false;
}