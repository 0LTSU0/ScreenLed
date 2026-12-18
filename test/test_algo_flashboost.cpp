#include <gtest/gtest.h>
#include <memory>
#include <thread>
#include <chrono>
#include <iostream>

#include <Mailbox.h>
#include <Commons.h>
#include <helpers.h>

#include <algoflashboost.h>

class AlgoTestFlashBoost : public ::testing::Test {
protected:

	std::vector<rgbValue> m_res;
	ScreenCapConfig m_conf;
	AlgoFlashBoost m_algo;

	const int testFrameWidth = 1920;
	const int testFrameHeight = 1080;

	void SetUp() override
	{
		m_algo = AlgoFlashBoost();
		m_conf = ScreenCapConfig();
		m_conf.c_algo = ScreenLedAlgorithm::FLASH_BOOST;
		m_res.assign(NUM_LED_SEGMENTS, rgbValue{});
	}

	void TearDown() override
	{
	}

};

TEST_F(AlgoTestFlashBoost, test_fullArea_flash_over_treshold)
{
	m_conf.c_analyzerScreenArea = activeScreenArea::FULL;

	std::vector<frameInstruction> inst;
	inst.push_back(frameInstruction{ 0, 0, testFrameWidth, testFrameHeight, { 50,100,150 } });
	auto frame_bright = createCustomFrame(testFrameWidth, testFrameHeight, inst);

	std::vector<frameInstruction> inst2;
	inst2.push_back(frameInstruction{ 0, 0, testFrameWidth, testFrameHeight,{ 10,10,10 } });
	auto frame_dark = createCustomFrame(testFrameWidth, testFrameHeight, inst2);


	// 1. feed dark frame. output is normal median
	m_algo.analyzeColors(m_res, m_conf, frame_dark);
	for (const auto& resSeg : m_res)
	{
		EXPECT_EQ(resSeg.r, 10);
		EXPECT_EQ(resSeg.g, 10);
		EXPECT_EQ(resSeg.b, 10);
	}

	// 2. feed bright frame. output should be at max brightness
	m_algo.analyzeColors(m_res, m_conf, frame_bright);
	for (const auto& resSeg : m_res)
	{
		EXPECT_EQ(resSeg.r, 85);
		EXPECT_EQ(resSeg.g, 170);
		EXPECT_EQ(resSeg.b, 255);
	}

	// 3. feed dark frame. output should be at "normal" brightness
	m_algo.analyzeColors(m_res, m_conf, frame_dark);
	for (const auto& resSeg : m_res)
	{
		EXPECT_EQ(resSeg.r, 10);
		EXPECT_EQ(resSeg.g, 10);
		EXPECT_EQ(resSeg.b, 10);
	}
}