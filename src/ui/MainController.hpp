#pragma once

#include "core/AppConfig.hpp"
#include "core/Engine.hpp"
#include "core/I18n.hpp"
#include "ui/PlotRenderer.hpp"

#include "lazcpp.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

namespace lazplot {

struct LaunchOptions {
    bool demoAutoStart = false;
    bool forceDark = false;
    bool portable = false;
    bool inspectMode = false;
    std::string langOverride;
    std::string inspectOutDir;
    std::string lfmOverridePath;
    std::string exeDir;
};

class MainController {
public:
    MainController(laz::Application &app, laz::Form &form, const LaunchOptions &opts);
    ~MainController();

    MainController(const MainController &) = delete;
    MainController &operator=(const MainController &) = delete;

    bool init(std::string *errOut = nullptr);

    // Runs automated 4-tab layout audit & PNG capture (used by --inspect / CI).
    int runInspect();

private:
    bool loadLayout(std::string *errOut);
    void bindControls();
    void detachCallbacks() noexcept;
    void loadConfigToUi();
    void readUiToConfig();
    void persistCurrentSourceFields();
    bool validateCurrentSourceFields(std::string &errOut) const;
    void refreshSerialPorts(bool preserveCurrentText);
    void updateSourceUiState();
    void applyTheme(bool dark, bool updateConfig = true);
    void populateLanguageCombo();
    void applyLanguage(const std::string &codeOrAuto, bool updateConfig = true);
    void refreshDpiScale();
    void clampPanOffset() noexcept;

    void onConnectClicked();
    void onPauseClicked();
    void onClearClicked();
    void onRecordCsvClicked();
    void onApplyFormatClicked();
    void onSendCommandSlot(size_t idx);
    void onLogExportClicked();
    void onUiTick();
    void onPeriodicTick();
    void updateStatusBar();
    void updateChannelGridStats();
    void refreshPlotSurface();
    void syncWindowComboFromValue(uint32_t winSamples);

    std::string openSaveFileDialog(const std::string &title,
                                   const std::string &filter,
                                   const std::string &defaultExt,
                                   const std::string &defaultFile);

    static size_t detectMaxLogRows() noexcept;
    static std::string formatTimestampMs(int64_t tsMs);

    laz::Application &app_;
    laz::Form &form_;
    LaunchOptions opts_;
    std::string configPath_;
    AppConfig cfg_;
    I18n i18n_;
    Engine engine_;
    PlotRenderer renderer_;
    PlotViewState view_;
    ChannelSnapshot liveSnap_;
    ChannelSnapshot frozenSnap_;
    std::shared_ptr<std::atomic<bool>> aliveFlag_ = std::make_shared<std::atomic<bool>>(true);

    // Timers (owned by form_)
    laz::Timer uiTimer_{nullptr};
    laz::Timer periodicTimer_{nullptr};

    // Cached widget handles from MainForm.lfm
    laz::ComboBox cbSource_{nullptr};
    laz::ComboBox cbPortOrHost_{nullptr};
    laz::Button btnRefreshPorts_{nullptr};
    laz::ComboBox cbBaudOrPort_{nullptr};
    laz::Button btnConnect_{nullptr};

    laz::Button btnPause_{nullptr};
    laz::ComboBox cbWindow_{nullptr};
    laz::CheckBox chkAutoY_{nullptr};
    laz::Edit edYMin_{nullptr};
    laz::Edit edYMax_{nullptr};
    laz::Button btnClear_{nullptr};
    laz::Button btnRecordCsv_{nullptr};
    laz::Button btnTheme_{nullptr};
    laz::ComboBox cbLang_{nullptr};

    laz::Panel plotHostPanel_{nullptr};
    laz::PaintBox plotCanvas_{nullptr};
    laz::PageControl bottomPages_{nullptr};
    laz::StatusBar statusBar_{nullptr};
    LazHandle statusConnPanel_ = nullptr;
    LazHandle statusRatePanel_ = nullptr;
    LazHandle statusLogPanel_ = nullptr;
    LazHandle statusFpsPanel_ = nullptr;

    // Tab 1: Source & Format
    laz::ComboBox cbDataBits_{nullptr};
    laz::ComboBox cbParity_{nullptr};
    laz::ComboBox cbStopBits_{nullptr};
    laz::CheckBox chkDtr_{nullptr};
    laz::CheckBox chkRts_{nullptr};
    laz::CheckBox chkAutoReconnect_{nullptr};
    laz::Edit edUdpPeerHost_{nullptr};
    laz::SpinEdit spUdpPeerPort_{nullptr};
    laz::SpinEdit spDemoChannels_{nullptr};
    laz::SpinEdit spDemoRate_{nullptr};
    laz::ComboBox cbDemoWave_{nullptr};

    laz::ComboBox cbParserKind_{nullptr};
    laz::CheckBox chkAsciiHeader_{nullptr};
    laz::ComboBox cbBinType_{nullptr};
    laz::SpinEdit spBinChannels_{nullptr};
    laz::CheckBox chkBigEndian_{nullptr};
    laz::Edit edFrameHeader_{nullptr};
    laz::ComboBox cbFrameLenMode_{nullptr};
    laz::ComboBox cbFrameChecksum_{nullptr};
    laz::CheckBox chkCsumIncLen_{nullptr};
    laz::Button btnApplyFormat_{nullptr};

    // Tab 2: Channels & Stats
    laz::StringGrid channelGrid_{nullptr};

    // Tab 3: Quick Commands
    laz::CheckBox chkPeriodicSend_{nullptr};
    laz::ComboBox cbPeriodicSlot_{nullptr};
    laz::SpinEdit spPeriodicMs_{nullptr};
    std::array<laz::Edit, kCommandSlotCount> edCmdName_{};
    std::array<laz::Edit, kCommandSlotCount> edCmdData_{};
    std::array<laz::CheckBox, kCommandSlotCount> chkCmdHex_{};
    std::array<laz::ComboBox, kCommandSlotCount> cbCmdEol_{};
    std::array<laz::Button, kCommandSlotCount> btnCmdSend_{};

    // Tab 4: Packet Log
    laz::Edit edLogFilter_{nullptr};
    laz::ComboBox cbLogMode_{nullptr};
    laz::CheckBox chkLogPause_{nullptr};
    laz::Button btnLogClear_{nullptr};
    laz::Button btnLogExport_{nullptr};
    laz::ListView logList_{nullptr};
    LazHandle logColTime_ = nullptr;
    LazHandle logColDir_ = nullptr;
    LazHandle logColPayload_ = nullptr;

    // Runtime UI state
    size_t maxLogRows_ = kDefaultLogMaxEntries;
    bool logPaused_ = false;
    uint64_t pausedLogSeq_ = 0;
    uint64_t lastLogSeq_ = 0;
    size_t lastLogCount_ = 0;
    LogDisplayMode logMode_ = LogDisplayMode::Ascii;
    bool filterDirty_ = false;
    std::string pendingFilterText_;
    std::chrono::steady_clock::time_point filterEditTime_{};
    enum class BannerKind { Idle, Connected, Disconnected, AppliedFormat, FormatUpdated, TxError, Custom };
    BannerKind bannerKind_ = BannerKind::Idle;
    std::string statusBanner_ = "Idle";
    std::atomic<uint64_t> statusEpoch_{0};
    bool draggingPlot_ = false;
    int32_t dragStartX_ = 0;
    size_t dragStartPan_ = 0;
    uint64_t uiTickCounter_ = 0;
    std::chrono::steady_clock::time_point fpsWindowStart_{};
    int fpsFrames_ = 0;
    double measuredFps_ = 0.0;
    bool uiWasRecording_ = false;
    bool suppressUiEvents_ = false;
    SourceKind currentUiSource_ = SourceKind::Demo;
    bool configLoaded_ = false;
    AppConfig savedBaselineCfg_{};
    bool userChangedSource_ = false;
    bool userChangedTheme_ = false;
    bool userChangedLanguage_ = false;
    bool inSyncEngineOp_ = false;
    bool shuttingDown_ = false;
};

} // namespace lazplot
