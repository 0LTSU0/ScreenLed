#ifndef MAINGUI_H
#define MAINGUI_H


#include <QMainWindow>
#include <QHBoxLayout>
#include <QThread>
#include <QTimer>

#include "consts.h"
#include "configurator.h"
#include "ScreenLedLib.h"

#include "receiverrunnerssh.h"
#include "receiverconsole.h"
#include "config_server/remoteConfigServer.h"

namespace Ui {
class MainGUI;
}

class MainGUI : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainGUI(QWidget *parent = nullptr);
    ~MainGUI();

private slots:
    void on_actionExit_triggered();

    void on_mainGUIAlgoSelect_currentIndexChanged(int index);

    void on_mainGUIAlgoSelect_currentTextChanged(const QString &arg1);

    void on_actionAbout_triggered();

    void on_actionConfiguration_triggered();

    void on_startButt_clicked();

    void on_startReceiversButt_clicked();

    void on_actionReceiver_console_triggered();

    void on_algoConfigButt_clicked();

    void on_actionRemote_config_triggered();

    void on_actionSourceAudio_triggered();

    void on_actionSourceVideo_triggered();

    void on_actionSourceAuto_triggered();

private:
    Ui::MainGUI *ui;

    // functions
    void populateAlgoSelect(bool blockSignals = false);
    void populateReceiverStatusRows();
    void onExitActions();
    bool startReceivers();
    bool stopReceivers();
    void periodicUIUpdate();
    void updateReceiverStatusRow(QString host, QString status);
    void updateAllSSHReceiverStatusRows(QString staus);
    void toggleAlgoSettingsButtonActive(bool);
    void configUpdateFromRemote(); //callback for config_server
    void startRemoteConfigServer();
    void stopRemoteConfigServer();
    void onSourceChanged(SendSource);
    void setSourceSelection(SendSource);

    // vars
    QVector<QHBoxLayout*> m_receiverStatusRows;
    runStatus m_libRunStatus = runStatus::IDLE;
    ReceiverRunnerSSH* m_rcvRunner = nullptr;
    QThread* m_rcvRunnerThread = nullptr;
    static constexpr int m_maxRcvRunnerLines = 100;
    std::vector<QString> m_rcvRunnerOutput;
    bool m_receiversRunning = false;
    bool m_receiverConsoleOpen = false;
    bool m_receiverConsoleInitialFillOngoing = false; // to prevent live output from being appended when console is just opened
    ReceiverConsole *m_receiverConsole = nullptr;
    QTimer *m_uiUpdateTimer = new QTimer(this);

    // config server
    ConfigHttpServer* m_configHttpServer = nullptr;

    // screenledlib things
    ScreenLedConfigurator m_screenLedConfigurator = ScreenLedConfigurator();
    ScreenLedLib m_screenLedLib = ScreenLedLib(m_screenLedConfigurator.getCurrentConfig());
};

#endif // MAINGUI_H
