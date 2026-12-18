#include <Analyzer.h>
#include <chrono>
#include <cstdlib>
#include "Log.h"

void Analyzer::updateConfig(ScreenCapConfig conf)
{
    LIB_INFO() << "Analyzer received conf update. Selected algo is now " << conf.c_algo;
    if (conf.c_algo == ScreenLedAlgorithm::FLASH_BOOST)
    {
        LIB_DEBUG() << "flashboost conf in algo update: flashTreshold "<< conf.c_algoFlashBoostConfig.c_flashTreshold
                    << " dimmingSpeed " << conf.c_algoFlashBoostConfig.c_dimmingSpeed
                    << " colorMethod " << static_cast<int>(conf.c_algoFlashBoostConfig.c_colorMethod);
    }
    std::lock_guard lock(m_confMutex);
	m_config = conf;
}

bool wasChange(const rgbAnalysisResult& current, const rgbAnalysisResult& prev)
{
	return current.rgb_values != prev.rgb_values;
}

bool wasChangeOverThreshold(const rgbAnalysisResult& current, const rgbAnalysisResult& prev)
{
	if (current.rgb_values.size() != prev.rgb_values.size())
	{
		return true;
	}

	int segmentsWithDiffOver1 = 0;
	for (auto i=0; i<current.rgb_values.size(); i++)
	{
		auto cur = current.rgb_values.at(i);
		auto pre = prev.rgb_values.at(i);
		if (std::abs(cur.r - pre.r) > 1 ||
			std::abs(cur.g - pre.g) > 1 ||
			std::abs(cur.b - pre.b) > 1)
		{
			segmentsWithDiffOver1++;
		}
	}
    return segmentsWithDiffOver1 > 3; // allow two segments to have change of 2
}

void Analyzer::run()
{
	m_running = true;
	int loopctr = 0;
	double processing_time_per_10 = 0;
	while (m_running)
	{
		auto pixelbuffer = m_mailbox->get();
		loopctr++;
		auto start_process_time = std::chrono::steady_clock::now();
		{
			std::lock_guard lock(m_confMutex);
			bool was_processed = true;
			switch (m_config.c_algo) {
			case ScreenLedAlgorithm::MEAN_DEFAULT:
				m_algoMean.analyzeColors(m_analysisResult.rgb_values, m_config, pixelbuffer);
				break;
			case ScreenLedAlgorithm::MEDIAN:
				m_algoMedian.analyzeColors(m_analysisResult.rgb_values, m_config, pixelbuffer);
				break;
			case ScreenLedAlgorithm::FLASH_BOOST:
				m_algoFlashBoost.analyzeColors(m_analysisResult.rgb_values, m_config, pixelbuffer);
				break;
			default:
                LIB_WARN() << "Unknown ScreenLedAlgorithm in analyzer. Cannot process frame";
				was_processed = false;
				break;
			}
			if (was_processed)
			{
				m_analysisResult.source_ss_timestamp = pixelbuffer.ss_timestamp;
				if (wasChange(m_analysisResult, m_prevAnalysisResult))
				{
					// especially on linux still image sometimes has a tiny variance where one channel in one segment sometimes changes by 1.
					// These need to be ignored here
					if (wasChangeOverThreshold(m_analysisResult, m_prevAnalysisResult))
					{
						m_analysisResult.last_change_ts = std::chrono::steady_clock::now();
					}
				}
				m_rgbDataMailbox->put(m_analysisResult);
				if (m_resultCallback != nullptr)
				{
					m_resultCallback(m_analysisResult);
				}
				m_prevAnalysisResult = m_analysisResult;
			}
		}
		auto end_process_time = std::chrono::steady_clock::now();
		processing_time_per_10 = processing_time_per_10 + std::chrono::duration<double>(end_process_time - start_process_time).count();
		if (loopctr % 10 == 0)
		{
			m_time_per_analyze = processing_time_per_10 / 10;
			processing_time_per_10 = 0;
		}
	}
}

void Analyzer::stop()
{
	m_running = false;
	wait();
}
