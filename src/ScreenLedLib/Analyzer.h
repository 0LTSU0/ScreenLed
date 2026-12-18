#pragma once

#include <QThread>
#include <functional>
#include <vector>
#include <Commons.h>
#include <Mailbox.h>
#include <algomean.h>
#include <algomedian.h>
#include <algoflashboost.h>

class Analyzer : public QThread
{
	Q_OBJECT
public:
	Analyzer(ScreenCapConfig conf, LatestOnlyMailbox<RawPixelBuffer>* mailbox, LatestOnlyMailbox<rgbAnalysisResult>* rgbResMailbox, std::function<void(rgbAnalysisResult)> resultCallback = nullptr)
		: m_config(conf)
		, m_mailbox(mailbox)
		, m_rgbDataMailbox(rgbResMailbox)
		, m_resultCallback(resultCallback) { };

	void updateConfig(ScreenCapConfig conf);
	void stop();

	std::atomic<double> m_time_per_analyze = 0.0;

protected:
	void run() override;

private:
	ScreenCapConfig m_config;
	mutable std::mutex m_confMutex;
	LatestOnlyMailbox<RawPixelBuffer>* m_mailbox;
	LatestOnlyMailbox<rgbAnalysisResult>* m_rgbDataMailbox;
	std::atomic<bool> m_running{ false };
	std::function<void(rgbAnalysisResult)> m_resultCallback;

	rgbAnalysisResult m_analysisResult;
	rgbAnalysisResult m_prevAnalysisResult;
	AlgoMean m_algoMean;
	AlgoMedian m_algoMedian;
	AlgoFlashBoost m_algoFlashBoost;
};
