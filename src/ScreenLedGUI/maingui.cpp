#include "maingui.h"
#include "algoconfigwidget.h"
#include "ui_maingui.h"
#include "aboutwindow.h"
#include "settingswindow.h"
#include "errordialog.h"
#include "algoconfigwindow.h"
#include "config_server/remoteConfigServer.h"
#include "qrcodewindow.h"
#include "Log.h"

#include <QApplication>
#include <QString>
#include <QMessageBox>
#include <QFile>
#include <QSignalBlocker>

MainGUI::MainGUI(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainGUI)
{
    ui->setupUi(this);
    ui->statusbar->showMessage("IDLE");
    setWindowTitle("ScreenLedGUI");

    populateAlgoSelect();
    populateReceiverStatusRows();
    setSourceSelection(m_screenLedConfigurator.getCurrentConfig().c_senderSource);

    connect(m_uiUpdateTimer, &QTimer::timeout, this, &MainGUI::periodicUIUpdate);
    m_uiUpdateTimer->start(1000);

    if (m_screenLedConfigurator.getCurrentConfig().c_configServerConf.enabled)
    {
        startRemoteConfigServer();
    }
}

MainGUI::~MainGUI()
{
    onExitActions();
    delete ui;
}

void MainGUI::populateAlgoSelect(bool blockSignals) {
    std::unique_ptr<QSignalBlocker> blocker;
    if (blockSignals) {
        blocker = std::make_unique<QSignalBlocker>(
            ui->mainGUIAlgoSelect
        );
    }

    auto currentConfig = m_screenLedConfigurator.getCurrentConfig();
    int activeIndex = 0;
    int i = 0;
    for (const auto& val : algoNameMap) {
        ui->mainGUIAlgoSelect->addItem(QString::fromStdString(val.first));
        if (val.second == currentConfig.c_algo) {
            activeIndex = i;
        }
        i++;
    }
    ui->mainGUIAlgoSelect->setCurrentIndex(activeIndex);
}

void MainGUI::populateReceiverStatusRows() {
    if (!m_receiverStatusRows.empty()) {
        for (auto row : m_receiverStatusRows) {
            QLayoutItem *item;
            while ((item = row->takeAt(0)) != nullptr) {
                if (item->widget()) delete item->widget();
                delete item;
            }
            ui->receiverStatusContainer->removeItem(row);
            delete row;
        }
        m_receiverStatusRows.clear();
    }

    for (auto client : m_screenLedConfigurator.getCurrentConfig().c_clientInfos) {
        QString statString = "Status N/A for this type";
        if (client.type == receiverType::RASPI_SSH) {
            statString = "Not running";
        }

        QString hostStr = QString("%1:%2").arg(QString::fromStdString(client.host)).arg(client.port);

        QHBoxLayout *rowLayout = new QHBoxLayout();
        rowLayout->addSpacerItem(new QSpacerItem(40, 20, QSizePolicy::Expanding, QSizePolicy::Minimum));
        rowLayout->addWidget(new QLabel(QString::fromStdString(receiverTypeValueMap[client.type])));
        rowLayout->addWidget(new QLabel(hostStr));
        rowLayout->addWidget(new QLabel(statString));
        rowLayout->addSpacerItem(new QSpacerItem(40, 20, QSizePolicy::Expanding, QSizePolicy::Minimum));

        ui->receiverStatusContainer->addLayout(rowLayout);
        m_receiverStatusRows.append(rowLayout);
    }
}

void MainGUI::updateReceiverStatusRow(QString host, QString status)
{
    // this is bad and very brittle. Should store something more sensible in m_receiverStatusRows than the rowLayouts
    for (auto& rowLayout : m_receiverStatusRows)
    {
        if (qobject_cast<QLabel*>(rowLayout->itemAt(2)->widget())->text().contains(host))
        {
            qobject_cast<QLabel*>(rowLayout->itemAt(3)->widget())->setText(status);
            return;
        }
    }
}

void MainGUI::updateAllSSHReceiverStatusRows(QString status)
{
    // this is bad and very brittle. Should store something more sensible in m_receiverStatusRows than the rowLayouts
    for (auto& rowLayout : m_receiverStatusRows)
    {
        if (qobject_cast<QLabel*>(rowLayout->itemAt(1)->widget())->text().contains("ssh"))
        {
            qobject_cast<QLabel*>(rowLayout->itemAt(3)->widget())->setText(status);
        }
    }
}

void MainGUI::onExitActions() {
    if (m_libRunStatus == runStatus::RUNNING) {
        on_startButt_clicked(); // if still running when exiting, stop the library first
    }

    // Make sure currently selected algo gets saved since its on the main window rather than configuration and thus has no save button
    m_screenLedConfigurator.updateCurrentConfig(m_screenLedConfigurator.getCurrentConfig(), true);

    stopReceivers();
}

void MainGUI::on_actionExit_triggered()
{
    onExitActions();
    QApplication::quit();
}


void MainGUI::on_mainGUIAlgoSelect_currentTextChanged(const QString &arg1)
{
    for (const auto& val : algoNameMap) {
        if (val.first == arg1.toStdString()) {
            auto conf = m_screenLedConfigurator.getCurrentConfig();
            conf.c_algo = val.second;
            m_screenLedConfigurator.updateCurrentConfig(conf, false); // dont flush algo select to disk
            m_screenLedLib.updateConfig(conf);
            toggleAlgoSettingsButtonActive(ScreenLedAlgorithmSupportsConfig(conf.c_algo));
            return;
        }
    }

    GUI_ERROR() << "WTF, the selected option in mainguialgoselect does not match any existing algotype";
}


void MainGUI::on_mainGUIAlgoSelect_currentIndexChanged(int index) {}


void MainGUI::on_actionAbout_triggered()
{
    AboutWindow *about = new AboutWindow(nullptr); // no parent for it to be a real window
    about->setAttribute(Qt::WA_DeleteOnClose);
    about->setWindowModality(Qt::ApplicationModal);
    about->show();
}


void MainGUI::on_actionConfiguration_triggered()
{
    if (m_libRunStatus != runStatus::IDLE) {
        auto reply = QMessageBox::question(this, "Warning", "ScreenLed is running. Opening settings will stop it, is this OK?",
                                           QMessageBox::Yes | QMessageBox::No);
        if (reply == QMessageBox::Yes) {
            on_startButt_clicked(); // stop
        } else {
            return;
        }
    }

    SettingsWindow *settings = new SettingsWindow(nullptr, // no parent for it to be a real window
                                                  m_screenLedConfigurator.getCurrentConfig(),
                                                  [this](ScreenCapConfig conf) {
                                                      m_screenLedConfigurator.updateCurrentConfig(conf, true);
                                                  },
                                                  m_screenLedConfigurator.getConfigFilePath());
    settings->setAttribute(Qt::WA_DeleteOnClose);
    settings->setWindowModality(Qt::ApplicationModal);
    connect(settings, &QObject::destroyed, this, [this]() {
        // refill when setting window is closed
        populateReceiverStatusRows();
        if (m_screenLedConfigurator.getCurrentConfig().c_configServerConf.enabled)
        {
            startRemoteConfigServer();
        } else {
            stopRemoteConfigServer();
        }
    });
    settings->show();
}


void MainGUI::on_startButt_clicked()
{
    switch (m_libRunStatus) {
    case runStatus::IDLE:
        GUI_INFO() << "Start LIB";
        m_screenLedLib.updateConfig(m_screenLedConfigurator.getCurrentConfig());
        m_screenLedLib.start();
        ui->startButt->setText("Stop");
        m_libRunStatus = runStatus::RUNNING;
        break;
    case runStatus::RUNNING:
        GUI_INFO() << "Stop LIB";
        m_screenLedLib.stop();
        ui->startButt->setText("Start");
        m_libRunStatus = runStatus::IDLE;
        break;
    default:
        break;
    }
}


void MainGUI::on_startReceiversButt_clicked()
{
    bool res = false;
    if (!m_receiversRunning ) {
        GUI_INFO() << "Starting ssh receivers";
        m_receiversRunning = true;
        res = startReceivers();
        if (res) {
            ui->startReceiversButt->setText("Stop (SSH) Receivers");
        } else {
            m_receiversRunning = false;
        }
    } else {
        GUI_INFO() << "Stopping ssh receivers";
        m_receiversRunning = false;
        res = stopReceivers();
        if (res) {
            ui->startReceiversButt->setText("Start (SSH) Receivers");
        }
    }
}

bool MainGUI::startReceivers() {
    // App config needs to have network interface selected for this to work so verify it first
    if (m_screenLedConfigurator.getCurrentConfig().c_preferredLocalNetworkInterface.empty())
    {
        (new ErrorDialog())->Error("Network interface for feedback channel must be set in settings before SSH runner can be used.");
        return false;
    }

    m_rcvRunner = new ReceiverRunnerSSH(m_screenLedConfigurator.getCurrentConfig().c_clientInfos, QString::fromStdString(m_screenLedConfigurator.getCurrentConfig().c_preferredLocalNetworkInterface));
    m_rcvRunnerThread = new QThread();
    m_rcvRunner->moveToThread(m_rcvRunnerThread);

    connect(m_rcvRunner, &ReceiverRunnerSSH::outputReady, this, [&](const QString &line) {
        static QRegularExpression regex = QRegularExpression("[\\r\\n]");
        QString trimmed = line;
        trimmed.remove(regex);
        m_rcvRunnerOutput.push_back(trimmed);
        if (m_rcvRunnerOutput.size() > m_maxRcvRunnerLines) {
            m_rcvRunnerOutput.erase(m_rcvRunnerOutput.begin());
        }
        if (m_receiverConsoleOpen && m_receiverConsole != nullptr && !m_receiverConsoleInitialFillOngoing) {
            m_receiverConsole->appendOutput(trimmed);
        }
        //qDebug() << "RCVRunner output: " << trimmed;
    });

    connect(m_rcvRunnerThread, &QThread::started, m_rcvRunner, &ReceiverRunnerSSH::start);
    connect(m_rcvRunner, &ReceiverRunnerSSH::finished, m_rcvRunnerThread, &QThread::quit);
    connect(m_rcvRunnerThread, &QThread::finished, m_rcvRunnerThread, &QObject::deleteLater);
    connect(m_rcvRunnerThread, &QThread::finished, this, [this]() {
        // Upon stop, we disable the start button while waiting for the python thread to exit. Once the thred emits finished it should be safe to enable again
        m_rcvRunner = nullptr;
        m_rcvRunnerThread = nullptr;
        ui->startReceiversButt->setEnabled(true);

        if (m_receiversRunning) {
            // if m_receiversRunning is set to True when we hit this, then the rcvRunner has exited unexpectedlys since
            // when stop button is pressed, m_receiversRunning is set to false before doing any real stop activities
            GUI_WARN() << "Seems m_rcvRunnerThread finished unexpectedly";
            m_receiversRunning = false;
            ui->startReceiversButt->setText("Start (SSH) Receivers");
        }
    });

    updateAllSSHReceiverStatusRows("Starting");
    m_rcvRunnerThread->start();
    return true;
}

bool MainGUI::stopReceivers() {
    if (m_rcvRunner != nullptr) {
        QMetaObject::invokeMethod(m_rcvRunner, "stop", Qt::DirectConnection);
        ui->startReceiversButt->setEnabled(false);
    }
    updateAllSSHReceiverStatusRows("Not running");
    return true;
}

void MainGUI::on_actionReceiver_console_triggered()
{
    if (m_receiverConsoleOpen) return;

    m_receiverConsole = new ReceiverConsole();
    m_receiverConsole->setAttribute(Qt::WA_DeleteOnClose);
    connect(m_receiverConsole, &QObject::destroyed, this, [this]() {
        m_receiverConsoleOpen = false;
        m_receiverConsole = nullptr;
    });
    if (!m_rcvRunnerOutput.empty()) { // if there already is something, fill it to the window
        m_receiverConsoleInitialFillOngoing = true;
        m_receiverConsole->fillInitialOutput(m_rcvRunnerOutput);
        m_receiverConsoleInitialFillOngoing = false;
    }
    m_receiverConsoleOpen = true;
    m_receiverConsole->show();
}

void MainGUI::periodicUIUpdate()
{
    auto currTime = std::chrono::system_clock::now();
    if (m_rcvRunner != nullptr)
    {
        for (auto& connection : m_rcvRunner->getAliveTimestamps())
        {
            if (connection.second == std::chrono::system_clock::time_point{}) continue; // alive ts not set -> dont update

            double secondsAgo =
                std::chrono::duration<double>(currTime - connection.second).count();
            QString status = "Running (last alive ";
            status.append(QString::number(secondsAgo, 'f', 1));
            status.append("s ago)");
            updateReceiverStatusRow(connection.first, status);
        }
    }

    QString remoteServerStatus;
    if (m_configHttpServer)
    {
        remoteServerStatus = m_configHttpServer->isRunning() ?
                                         " | Remote config server running" :
                                         " | Remote config server not running";
    } else {
        remoteServerStatus = " | Remote config server not initialized";
    }


    if (m_screenLedLib.m_screenLedLibIsRunning)
    {
        ui->statusbar->showMessage("Running FPS: " + QString::number(m_screenLedLib.getScreenCapFPS(), 'f', 1) +
                                   " Avg ss to sent delay: " + QString::number(m_screenLedLib.getAvgSSToSentDelay().count(), 'f', 0) + "ms" +
                                   remoteServerStatus);
    } else {
        ui->statusbar->showMessage("IDLE" + remoteServerStatus);
    }
}

void MainGUI::toggleAlgoSettingsButtonActive(bool activate)
{
    ui->algoConfigButt->setEnabled(activate);
}

void MainGUI::on_algoConfigButt_clicked()
{
    auto currentConf = m_screenLedConfigurator.getCurrentConfig();
    QWidget* configWidget = nullptr;
    switch(currentConf.c_algo) {
    case ScreenLedAlgorithm::FLASH_BOOST:
        configWidget = buildConfigWidget(currentConf.c_algoFlashBoostConfig);
        break;
    default:
        break;
    }

    if (configWidget != nullptr)
    {
        AlgoConfigWindow *confWindow = new AlgoConfigWindow(nullptr, configWidget); // no parent for it to be a real window
        confWindow->exec();
        auto config = m_screenLedConfigurator.getCurrentConfig(); // re-get in case it changed elsewhere
        config.c_algoFlashBoostConfig = currentConf.c_algoFlashBoostConfig;
        m_screenLedConfigurator.updateCurrentConfig(config, true);
        m_screenLedLib.updateConfig(m_screenLedConfigurator.getCurrentConfig());
    }
}

void MainGUI::configUpdateFromRemote()
{
    GUI_INFO() << "configUpdateFromRemote() callback. Pushing new config to lib";
    m_screenLedLib.updateConfig(m_screenLedConfigurator.getCurrentConfig());
    populateAlgoSelect(true);
}

void MainGUI::on_actionRemote_config_triggered()
{
    if (!m_configHttpServer)
    {
        (new ErrorDialog())->Error("Remote config server is not enabled or initialization has failed!");
        return;
    }

    QrCodeWindow *qrWidow = new QrCodeWindow(m_configHttpServer->getConfigURL(), nullptr); // no parent for it to be a real window
    qrWidow->setAttribute(Qt::WA_DeleteOnClose);
    qrWidow->setWindowModality(Qt::ApplicationModal);
    qrWidow->show();
}

void MainGUI::startRemoteConfigServer()
{
    if (m_configHttpServer) {
        GUI_DEBUG() << "startRemoteConfigServer() called but server already initialized. Not doing anything";
        return;
    }
    m_configHttpServer = new ConfigHttpServer(&m_screenLedConfigurator);
    if (!m_configHttpServer->start())
    {
        (new ErrorDialog())->Error("Failed to start ConfigHttpServer. Remote configuration interface is unavailable.");
    } else {
        m_configHttpServer->addChangeListener([this]() {
            configUpdateFromRemote();
        });
    }
}

void MainGUI::stopRemoteConfigServer()
{
    if (!m_configHttpServer)
    {
        GUI_DEBUG() << "stopRemoteConfigServer() called but server already not initialized. Not doing anything";
        return;
    }

    m_configHttpServer->stop();
    delete m_configHttpServer;
}

void MainGUI::onSourceChanged(SendSource newSource)
{
    auto config = m_screenLedConfigurator.getCurrentConfig();
    config.c_senderSource = newSource;
    m_screenLedConfigurator.updateCurrentConfig(config, false);
    setSourceSelection(newSource);
}

void MainGUI::on_actionSourceAudio_triggered()
{
    onSourceChanged(SendSource::AUDIO);
}

void MainGUI::on_actionSourceVideo_triggered()
{
    onSourceChanged(SendSource::VIDEO);
}

void MainGUI::on_actionSourceAuto_triggered()
{
    onSourceChanged(SendSource::AUTO);
}

void MainGUI::setSourceSelection(SendSource s)
{
    switch (s)
    {
    case SendSource::VIDEO:
        ui->actionSourceVideo->setChecked(true);
        ui->actionSourceAudio->setChecked(false);
        ui->actionSourceAuto->setChecked(false);
        break;
    case SendSource::AUDIO:
        ui->actionSourceAudio->setChecked(true);
        ui->actionSourceVideo->setChecked(false);
        ui->actionSourceAuto->setChecked(false);
        break;
    case SendSource::AUTO:
        ui->actionSourceAuto->setChecked(true);
        ui->actionSourceVideo->setChecked(false);
        ui->actionSourceAudio->setChecked(false);
        break;
    default:
        break;
    }
    m_screenLedLib.setSource(s);
}