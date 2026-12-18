#include "ui/MainController.hpp"
#include "EmbeddedMainFormLfm.hpp"
#include "core/FloatFormat.hpp"
#include "core/PathUtil.hpp"
#include "lazcpp_inspect.hpp"
#include "parser/IParser.hpp"
#include "transport/ITransport.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <locale>
#include <vector>

#if defined(__linux__)
#include <link.h>
#endif

namespace lazplot {

namespace {

constexpr uint32_t kWindowPresets[] = {200, 500, 1000, 2000, 5000, 10000, 20000, 50000};
constexpr int32_t kPenStyleClear = 7; // FPC/LCL TFPPenStyle::psClear

template <typename W>
W findWidget(laz::Form &form, const char *name) {
    LazHandle h = LAZ_INVOKE(laz_find_component, form.raw(), name);
    return W(h);
}

void setPanelText(LazHandle panel, const std::string &text) {
    if (panel) {
        LAZ_INVOKE(laz_prop_set_str, panel, "Text", text.c_str());
    }
}

std::string escapeLclMnemonic(const std::string &text) {
    std::string out;
    out.reserve(text.size() + 4);
    for (char c : text) {
        if (c == '&') out += "&&";
        else out.push_back(c);
    }
    return out;
}

void setCompCaption(laz::Form &form, const char *name, const std::string &text, bool escapeMnemonic = true) {
    LazHandle h = LAZ_INVOKE(laz_find_component, form.raw(), name);
    if (!h) return;
    std::string cap = escapeMnemonic ? escapeLclMnemonic(text) : text;
    LAZ_INVOKE(laz_prop_set_str, h, "Caption", cap.c_str());
}

void setBtnCaption(laz::Button &btn, const std::string &text) {
    if (btn) {
        btn.caption(escapeLclMnemonic(text));
    }
}

void refreshComboItems(laz::ComboBox &cb, const std::vector<std::string> &items) {
    if (!cb || items.empty()) return;
    int32_t prev = cb.itemIndex();
    cb.items().clear();
    for (const auto &s : items) {
        cb.addItem(s);
    }
    int32_t clamped = std::clamp<int32_t>(prev < 0 ? 0 : prev, 0, static_cast<int32_t>(items.size()) - 1);
    cb.itemIndex(clamped);
}

struct ScopedBoolGuard {
    bool &flag;
    bool prev;
    explicit ScopedBoolGuard(bool &f) noexcept : flag(f), prev(f) { flag = true; }
    ~ScopedBoolGuard() { flag = prev; }
};

} // namespace

MainController::MainController(laz::Application &app, laz::Form &form, const LaunchOptions &opts)
    : app_(app),
      form_(form),
      opts_(opts),
      maxLogRows_(detectMaxLogRows()),
      fpsWindowStart_(std::chrono::steady_clock::now()) {}

MainController::~MainController() {
    shuttingDown_ = true;
    if (aliveFlag_) aliveFlag_->store(false, std::memory_order_release);
    if (uiTimer_) uiTimer_.enabled(false);
    if (periodicTimer_) periodicTimer_.enabled(false);
    engine_.setStatusCallback(nullptr);
    engine_.shutdown();
    detachCallbacks();
}

void MainController::detachCallbacks() noexcept {
    try {
        if (uiTimer_) uiTimer_.clearEvent("OnTimer");
        if (periodicTimer_) periodicTimer_.clearEvent("OnTimer");
        if (form_) {
            form_.onCloseQuery(nullptr);
            form_.clearEvent("OnResize");
        }
        if (plotCanvas_) {
            plotCanvas_.clearEvent("OnPaint");
            plotCanvas_.onMouseDown(nullptr);
            plotCanvas_.onMouseUp(nullptr);
            plotCanvas_.onMouseMove(nullptr);
            plotCanvas_.clearEvent("OnMouseLeave");
            plotCanvas_.onMouseWheel(nullptr);
            plotCanvas_.clearEvent("OnDblClick");
        }
        if (plotHostPanel_) plotHostPanel_.onMouseWheel(nullptr);
        if (channelGrid_) {
            channelGrid_.onSelectCell(nullptr);
            channelGrid_.onDrawCell(nullptr);
        }
        if (logList_) logList_.onData(nullptr);
        if (cbSource_) cbSource_.clearEvent("OnChange");
        if (btnRefreshPorts_) btnRefreshPorts_.clearEvent("OnClick");
        if (btnConnect_) btnConnect_.clearEvent("OnClick");
        if (btnPause_) btnPause_.clearEvent("OnClick");
        if (cbWindow_) cbWindow_.clearEvent("OnChange");
        if (chkAutoY_) chkAutoY_.clearEvent("OnChange");
        if (edYMin_) edYMin_.clearEvent("OnChange");
        if (edYMax_) edYMax_.clearEvent("OnChange");
        if (btnClear_) btnClear_.clearEvent("OnClick");
        if (btnRecordCsv_) btnRecordCsv_.clearEvent("OnClick");
        if (btnTheme_) btnTheme_.clearEvent("OnClick");
        if (cbLang_) cbLang_.clearEvent("OnChange");
        if (spDemoRate_) spDemoRate_.clearEvent("OnChange");
        if (btnApplyFormat_) btnApplyFormat_.clearEvent("OnClick");
        if (chkPeriodicSend_) chkPeriodicSend_.clearEvent("OnChange");
        if (spPeriodicMs_) spPeriodicMs_.clearEvent("OnChange");
        if (edLogFilter_) edLogFilter_.clearEvent("OnChange");
        if (cbLogMode_) cbLogMode_.clearEvent("OnChange");
        if (chkLogPause_) chkLogPause_.clearEvent("OnChange");
        if (btnLogClear_) btnLogClear_.clearEvent("OnClick");
        if (btnLogExport_) btnLogExport_.clearEvent("OnClick");
        for (size_t i = 0; i < kCommandSlotCount; ++i) {
            if (btnCmdSend_[i]) btnCmdSend_[i].clearEvent("OnClick");
            if (chkCmdHex_[i]) chkCmdHex_[i].clearEvent("OnChange");
        }
    } catch (...) {
        // Never throw from destructor teardown
    }
}

size_t MainController::detectMaxLogRows() noexcept {
#if defined(LAZPLOT_LINUX_WS_GTK2)
    return 5000u;
#elif defined(__linux__)
    bool foundGtk2 = false;
    dl_iterate_phdr(
        [](struct dl_phdr_info *info, size_t, void *data) -> int {
            if (info && info->dlpi_name && std::strstr(info->dlpi_name, "libgtk-x11-2.0.so") != nullptr) {
                *static_cast<bool *>(data) = true;
                return 1;
            }
            return 0;
        },
        &foundGtk2);
    return foundGtk2 ? 5000u : kDefaultLogMaxEntries;
#else
    return kDefaultLogMaxEntries;
#endif
}

std::string MainController::formatTimestampMs(int64_t tsMs) {
    if (tsMs <= 0) return "00:00:00.000";
    std::time_t secs = static_cast<std::time_t>(tsMs / 1000);
    int ms = static_cast<int>(tsMs % 1000);
    if (ms < 0) ms += 1000;
    std::tm tmBuf{};
#ifdef _WIN32
    localtime_s(&tmBuf, &secs);
#else
    localtime_r(&secs, &tmBuf);
#endif
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d.%03d",
                  tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec, ms);
    return std::string(buf);
}

void MainController::refreshDpiScale() {
    if (!form_) return;
    int64_t formPpi64 = 96;
    LAZ_INVOKE(laz_prop_get_int, form_.raw(), "PixelsPerInch", &formPpi64);
    int32_t formPpi = (formPpi64 >= 96 && formPpi64 <= 480) ? static_cast<int32_t>(formPpi64) : 96;
    view_.dpiScale = std::clamp(static_cast<double>(formPpi) / 96.0, 1.0, 3.0);
}

void MainController::clampPanOffset() noexcept {
    const ChannelSnapshot &snap = view_.paused ? frozenSnap_ : liveSnap_;
    size_t maxPan = (snap.sampleCount > view_.windowSamples) ? (snap.sampleCount - view_.windowSamples) : 0u;
    if (view_.panOffsetFromEnd > maxPan) {
        view_.panOffsetFromEnd = maxPan;
    }
}

bool MainController::loadLayout(std::string *errOut) {
    namespace fs = std::filesystem;
    // Priority 1: --lfm <path> explicit CLI override
    if (!opts_.lfmOverridePath.empty()) {
        if (form_.loadFromFile(opts_.lfmOverridePath)) return true;
        if (errOut) *errOut = "Failed to load --lfm file: " + opts_.lfmOverridePath;
        return false;
    }

    // Priority 2: sibling <exe_dir>/forms/MainForm.lfm (dev hot-reload without recompiling C++)
    if (!opts_.exeDir.empty()) {
        std::error_code ec;
        fs::path devLfm = pathutil::utf8ToPath(opts_.exeDir) / "forms" / "MainForm.lfm";
        if (fs::exists(devLfm, ec)) {
            std::string utf8 = pathutil::pathToUtf8(devLfm);
            if (form_.loadFromFile(utf8)) return true;
        }
    }

    // Priority 3: built-in embedded byte-array MainForm.lfm (100% standalone single-file)
    if (form_.loadFromMemory(kMainFormLfm, static_cast<int32_t>(kMainFormLfmLen))) {
        return true;
    }
    if (errOut) *errOut = "Failed to load embedded MainForm.lfm";
    return false;
}

bool MainController::init(std::string *errOut) {
    if (!loadLayout(errOut)) return false;

    configPath_ = AppConfig::resolveConfigPath(opts_.portable, opts_.exeDir);
    if (!opts_.inspectMode) {
        configLoaded_ = cfg_.loadFromFile(configPath_);
    }
    savedBaselineCfg_ = cfg_;
    if (opts_.forceDark) {
        cfg_.darkMode = true;
    }
    if (opts_.demoAutoStart) {
        cfg_.source = SourceKind::Demo;
    }

    // Load optional external lang/*.ini packs (exe dir first, then user config dir overrides)
    {
        namespace fs = std::filesystem;
        if (!opts_.exeDir.empty()) {
            i18n_.loadExternalDirectory(pathutil::pathToUtf8(pathutil::utf8ToPath(opts_.exeDir) / "lang"));
        }
        fs::path cfgParent = pathutil::utf8ToPath(configPath_).parent_path();
        if (!cfgParent.empty()) {
            i18n_.loadExternalDirectory(pathutil::pathToUtf8(cfgParent / "lang"));
        }
    }
    view_.i18n = &i18n_;

    engine_.channels().snapshot(liveSnap_, 0);
    engine_.channels().snapshot(frozenSnap_, 0);

    bindControls();
    populateLanguageCombo();
    loadConfigToUi();
    updateSourceUiState();

    // Activate initial language (CLI --lang overrides without mutating saved baseline)
    std::string initLang = !opts_.langOverride.empty()
                               ? opts_.langOverride
                               : (opts_.inspectMode ? std::string("en") : cfg_.language);
    applyLanguage(initLang, false);
    applyTheme(cfg_.darkMode, false);

    // Wire Engine background status notifications safely through AliveToken -> UI thread
    engine_.setStatusCallback([this, tok = laz::AliveToken(aliveFlag_)](bool connected, const std::string &msg) {
        if (laz::Runtime::isUIThread() && inSyncEngineOp_) {
            return;
        }
        uint64_t expectedEpoch = statusEpoch_.load(std::memory_order_acquire);
        laz::Runtime::postToUI(tok, [this, expectedEpoch, connected, msg]() {
            if (shuttingDown_) return;
            bool runningNow = engine_.isRunning();
            setBtnCaption(btnConnect_, i18n_.tr(runningNow ? StrId::BtnDisconnect : StrId::BtnConnect));
            if (statusEpoch_.load(std::memory_order_acquire) == expectedEpoch) {
                if (connected && runningNow) {
                    bannerKind_ = BannerKind::Connected;
                    statusBanner_ = i18n_.format(StrId::StatusConnectedFmt, engine_.transportDescription());
                } else if (!msg.empty()) {
                    bannerKind_ = BannerKind::Custom;
                    statusBanner_ = msg;
                }
            }
            updateStatusBar();
        });
    });

    // 60 Hz UI refresh timer (16 ms)
    uiTimer_ = laz::Timer::create(form_.raw());
    uiTimer_.interval(16).onTimer([this]() { onUiTick(); }).enabled(!opts_.inspectMode);

    // Periodic quick command timer
    periodicTimer_ = laz::Timer::create(form_.raw());
    periodicTimer_.interval(static_cast<int32_t>(cfg_.periodicSendMs))
        .onTimer([this]() { onPeriodicTick(); })
        .enabled(false);

    // Fixed graceful shutdown sequence: stop timers -> invalidate AliveToken -> Engine::shutdown() -> save config
    form_.onCloseQuery([this](LazHandle, bool &canClose) {
        shuttingDown_ = true;
        if (aliveFlag_) aliveFlag_->store(false, std::memory_order_release);
        if (uiTimer_) uiTimer_.enabled(false);
        if (periodicTimer_) periodicTimer_.enabled(false);
        readUiToConfig();
        engine_.setStatusCallback(nullptr);
        engine_.shutdown();
        if (!opts_.inspectMode) {
            // Do not let one-off CLI flags (--demo / --dark / --lang) permanently overwrite saved or default preferences
            AppConfig toSave = cfg_;
            if (opts_.demoAutoStart && !userChangedSource_) {
                toSave.source = savedBaselineCfg_.source;
            }
            if (opts_.forceDark && !userChangedTheme_) {
                toSave.darkMode = savedBaselineCfg_.darkMode;
            }
            if (!opts_.langOverride.empty() && !userChangedLanguage_) {
                toSave.language = savedBaselineCfg_.language;
            }
            toSave.saveToFile(configPath_);
        }
        canClose = true;
    });

    form_.onResize([this]() {
        if (!shuttingDown_) {
            refreshDpiScale();
        }
    });

    if (opts_.demoAutoStart && !opts_.inspectMode) {
        onConnectClicked();
    }
    return true;
}

void MainController::bindControls() {
    cbSource_ = findWidget<laz::ComboBox>(form_, "CbSource");
    cbPortOrHost_ = findWidget<laz::ComboBox>(form_, "CbPortOrHost");
    btnRefreshPorts_ = findWidget<laz::Button>(form_, "BtnRefreshPorts");
    cbBaudOrPort_ = findWidget<laz::ComboBox>(form_, "CbBaudOrPort");
    btnConnect_ = findWidget<laz::Button>(form_, "BtnConnect");

    btnPause_ = findWidget<laz::Button>(form_, "BtnPause");
    cbWindow_ = findWidget<laz::ComboBox>(form_, "CbWindow");
    chkAutoY_ = findWidget<laz::CheckBox>(form_, "ChkAutoY");
    edYMin_ = findWidget<laz::Edit>(form_, "EdYMin");
    edYMax_ = findWidget<laz::Edit>(form_, "EdYMax");
    btnClear_ = findWidget<laz::Button>(form_, "BtnClear");
    btnRecordCsv_ = findWidget<laz::Button>(form_, "BtnRecordCsv");
    btnTheme_ = findWidget<laz::Button>(form_, "BtnTheme");
    cbLang_ = findWidget<laz::ComboBox>(form_, "CbLang");

    plotHostPanel_ = findWidget<laz::Panel>(form_, "PlotHostPanel");
    plotCanvas_ = findWidget<laz::PaintBox>(form_, "PlotCanvas");
    bottomPages_ = findWidget<laz::PageControl>(form_, "BottomPages");
    statusBar_ = findWidget<laz::StatusBar>(form_, "StatusBar");

    refreshDpiScale();
    auto scalePx = [this](int32_t px) -> int32_t {
        return static_cast<int32_t>(std::lround(static_cast<double>(px) * view_.dpiScale));
    };

    if (statusBar_) {
        statusConnPanel_ = statusBar_.addPanel("Idle", scalePx(260));
        statusRatePanel_ = statusBar_.addPanel("0 sps | 0.0 KB/s", scalePx(200));
        statusLogPanel_ = statusBar_.addPanel("Frames: 0 | Bad: 0 | CSV: Off", scalePx(300));
        statusFpsPanel_ = statusBar_.addPanel("0 FPS", scalePx(160));
    }

    // Tab 1
    cbDataBits_ = findWidget<laz::ComboBox>(form_, "CbDataBits");
    cbParity_ = findWidget<laz::ComboBox>(form_, "CbParity");
    cbStopBits_ = findWidget<laz::ComboBox>(form_, "CbStopBits");
    chkDtr_ = findWidget<laz::CheckBox>(form_, "ChkDtr");
    chkRts_ = findWidget<laz::CheckBox>(form_, "ChkRts");
    chkAutoReconnect_ = findWidget<laz::CheckBox>(form_, "ChkAutoReconnect");
    edUdpPeerHost_ = findWidget<laz::Edit>(form_, "EdUdpPeerHost");
    spUdpPeerPort_ = findWidget<laz::SpinEdit>(form_, "SpUdpPeerPort");
    spDemoChannels_ = findWidget<laz::SpinEdit>(form_, "SpDemoChannels");
    spDemoRate_ = findWidget<laz::SpinEdit>(form_, "SpDemoRate");
    cbDemoWave_ = findWidget<laz::ComboBox>(form_, "CbDemoWave");

    cbParserKind_ = findWidget<laz::ComboBox>(form_, "CbParserKind");
    chkAsciiHeader_ = findWidget<laz::CheckBox>(form_, "ChkAsciiHeader");
    cbBinType_ = findWidget<laz::ComboBox>(form_, "CbBinType");
    spBinChannels_ = findWidget<laz::SpinEdit>(form_, "SpBinChannels");
    chkBigEndian_ = findWidget<laz::CheckBox>(form_, "ChkBigEndian");
    edFrameHeader_ = findWidget<laz::Edit>(form_, "EdFrameHeader");
    cbFrameLenMode_ = findWidget<laz::ComboBox>(form_, "CbFrameLenMode");
    cbFrameChecksum_ = findWidget<laz::ComboBox>(form_, "CbFrameChecksum");
    chkCsumIncLen_ = findWidget<laz::CheckBox>(form_, "ChkCsumIncLen");
    btnApplyFormat_ = findWidget<laz::Button>(form_, "BtnApplyFormat");

    // Tab 2: ChannelGrid
    channelGrid_ = findWidget<laz::StringGrid>(form_, "ChannelGrid");
    if (channelGrid_) {
        channelGrid_.colCount(7).rowCount(static_cast<int32_t>(kMaxChannels + 1));
        channelGrid_.cell(0, 0, "Channel").colWidth(0, scalePx(120));
        channelGrid_.cell(1, 0, "Visible").colWidth(1, scalePx(68));
        channelGrid_.cell(2, 0, "Color").colWidth(2, scalePx(64));
        channelGrid_.cell(3, 0, "Latest").colWidth(3, scalePx(110));
        channelGrid_.cell(4, 0, "Min").colWidth(4, scalePx(110));
        channelGrid_.cell(5, 0, "Max").colWidth(5, scalePx(110));
        channelGrid_.cell(6, 0, "Mean").colWidth(6, scalePx(110));

        channelGrid_.onSelectCell([this](int32_t col, int32_t row, bool &canSelect) {
            if (shuttingDown_) return;
            if (row >= 1 && row <= static_cast<int32_t>(kMaxChannels) && (col == 1 || col == 2)) {
                size_t chIdx = static_cast<size_t>(row - 1);
                engine_.channels().toggleChannelEnabled(chIdx);
                bool nowEnabled = engine_.channels().isChannelEnabled(chIdx);
                liveSnap_.meta[chIdx].enabled = nowEnabled;
                if (view_.paused) {
                    frozenSnap_.meta[chIdx].enabled = nowEnabled;
                }
                updateChannelGridStats();
                channelGrid_.invalidate();
                refreshPlotSurface();
                canSelect = false; // allows repeated clicks on same cell to toggle cleanly
            }
        });

        channelGrid_.onDrawCell([this](laz::Canvas cv, int32_t col, int32_t row,
                                       int32_t l, int32_t t, int32_t r, int32_t b, uint32_t) {
            if (shuttingDown_ || row < 1 || row > static_cast<int32_t>(kMaxChannels) || col != 2) return;
            const PlotPalette &pal = getPlotPalette(view_.darkMode);
            const auto &meta = view_.paused ? frozenSnap_.meta : liveSnap_.meta;
            RgbaColor colRgba = pal.traces[meta[static_cast<size_t>(row - 1)].colorIndex % kMaxChannels];
            uint32_t bg = view_.darkMode ? laz::colorRgb(24, 26, 32) : laz::colorRgb(255, 255, 255);
            if (r - l > 2 && b - t > 2) {
                cv.pen(bg, 1, kPenStyleClear).brush(bg, 0).rectangle(l + 1, t + 1, r - 1, b - 1);
            }
            int32_t padX = std::min<int32_t>(8, std::max<int32_t>(2, (r - l) / 5));
            int32_t padY = std::min<int32_t>(5, std::max<int32_t>(2, (b - t) / 5));
            if (l + padX < r - padX && t + padY < b - padY) {
                uint32_t sw = colRgba.toLclColor();
                cv.pen(sw, 1, kPenStyleClear).brush(sw, 0).rectangle(l + padX, t + padY, r - padX, b - padY);
            }
        });
    }

    // Tab 3: Quick Commands
    chkPeriodicSend_ = findWidget<laz::CheckBox>(form_, "ChkPeriodicSend");
    cbPeriodicSlot_ = findWidget<laz::ComboBox>(form_, "CbPeriodicSlot");
    spPeriodicMs_ = findWidget<laz::SpinEdit>(form_, "SpPeriodicMs");
    for (size_t i = 0; i < kCommandSlotCount; ++i) {
        std::string idx = std::to_string(i);
        edCmdName_[i] = findWidget<laz::Edit>(form_, ("EdCmdName" + idx).c_str());
        edCmdData_[i] = findWidget<laz::Edit>(form_, ("EdCmdData" + idx).c_str());
        chkCmdHex_[i] = findWidget<laz::CheckBox>(form_, ("ChkCmdHex" + idx).c_str());
        cbCmdEol_[i] = findWidget<laz::ComboBox>(form_, ("CbCmdEol" + idx).c_str());
        btnCmdSend_[i] = findWidget<laz::Button>(form_, ("BtnCmdSend" + idx).c_str());
        if (btnCmdSend_[i]) {
            btnCmdSend_[i].onClick([this, i]() {
                if (!shuttingDown_) onSendCommandSlot(i);
            });
        }
        if (chkCmdHex_[i]) {
            chkCmdHex_[i].onChange([this, i]() {
                if (shuttingDown_ || suppressUiEvents_) return;
                if (cbCmdEol_[i]) cbCmdEol_[i].enabled(!chkCmdHex_[i].checked());
            });
        }
    }

    // Tab 4: Virtual Packet Log
    edLogFilter_ = findWidget<laz::Edit>(form_, "EdLogFilter");
    cbLogMode_ = findWidget<laz::ComboBox>(form_, "CbLogMode");
    chkLogPause_ = findWidget<laz::CheckBox>(form_, "ChkLogPause");
    btnLogClear_ = findWidget<laz::Button>(form_, "BtnLogClear");
    btnLogExport_ = findWidget<laz::Button>(form_, "BtnLogExport");
    logList_ = findWidget<laz::ListView>(form_, "LogListView");

    if (logList_) {
        logList_.addColumn("#", scalePx(72));
        logColTime_ = logList_.addColumn("Time", scalePx(104));
        logColDir_ = logList_.addColumn("Dir", scalePx(54));
        logColPayload_ = logList_.addColumn("Payload", scalePx(720));

        logList_.onData([this](laz::ListItem item, int32_t index) {
            if (shuttingDown_ || !item || index < 0) return;
            if (logPaused_ && pausedLogSeq_ == 0) return;
            LogEntryView entry;
            uint64_t maxSeq = logPaused_ ? pausedLogSeq_ : 0u;
            if (!engine_.logs().getNewestFirst(static_cast<size_t>(index), entry, maxSeq)) {
                return;
            }
            item.caption(std::to_string(entry.seq));
            item.addSubItem(formatTimestampMs(entry.tsMs));
            item.addSubItem(LogStore::directionLabel(entry.dir));
            item.addSubItem(LogStore::formatPayload(entry.payload.data(), entry.payload.size(), logMode_));
        });
    }

    // Wire events
    if (cbSource_) {
        cbSource_.onChange([this]() {
            if (shuttingDown_ || suppressUiEvents_) return;
            userChangedSource_ = true;
            persistCurrentSourceFields();
            updateSourceUiState();
        });
    }
    if (btnRefreshPorts_) {
        btnRefreshPorts_.onClick([this]() {
            if (!shuttingDown_) refreshSerialPorts(true);
        });
    }
    if (btnConnect_) {
        btnConnect_.onClick([this]() {
            if (!shuttingDown_) onConnectClicked();
        });
    }

    if (btnPause_) {
        btnPause_.onClick([this]() {
            if (!shuttingDown_) onPauseClicked();
        });
    }
    if (cbWindow_) {
        cbWindow_.onChange([this]() {
            if (shuttingDown_ || suppressUiEvents_) return;
            int32_t idx = cbWindow_.itemIndex();
            if (idx >= 0 && idx < static_cast<int32_t>(sizeof(kWindowPresets) / sizeof(kWindowPresets[0]))) {
                view_.windowSamples = kWindowPresets[idx];
                cfg_.windowSamples = view_.windowSamples;
                clampPanOffset();
                refreshPlotSurface();
            }
        });
    }
    if (chkAutoY_) {
        chkAutoY_.onChange([this]() {
            if (shuttingDown_ || suppressUiEvents_) return;
            view_.autoScaleY = chkAutoY_.checked();
            cfg_.autoScaleY = view_.autoScaleY;
            if (edYMin_) edYMin_.enabled(!view_.autoScaleY);
            if (edYMax_) edYMax_.enabled(!view_.autoScaleY);
            // Coalesce high-frequency mouse moves via invalidate() instead of synchronous repaint()
            plotCanvas_.invalidate();
        });
    }
    auto applyManualY = [this]() {
        if (shuttingDown_ || suppressUiEvents_) return;
        double lo = 0.0, hi = 0.0;
        if (edYMin_ && edYMax_ &&
            floatfmt::parseFiniteDouble(edYMin_.text(), lo) &&
            floatfmt::parseFiniteDouble(edYMax_.text(), hi) &&
            hi > lo) {
            view_.manualYMin = lo;
            view_.manualYMax = hi;
            cfg_.yMin = lo;
            cfg_.yMax = hi;
            refreshPlotSurface();
        }
    };
    if (edYMin_) edYMin_.onChange(applyManualY);
    if (edYMax_) edYMax_.onChange(applyManualY);

    if (btnClear_) btnClear_.onClick([this]() { if (!shuttingDown_) onClearClicked(); });
    if (btnRecordCsv_) btnRecordCsv_.onClick([this]() { if (!shuttingDown_) onRecordCsvClicked(); });
    if (btnTheme_) {
        btnTheme_.onClick([this]() {
            if (shuttingDown_) return;
            userChangedTheme_ = true;
            applyTheme(!view_.darkMode, true);
        });
    }
    if (cbLang_) {
        cbLang_.onChange([this]() {
            if (shuttingDown_ || suppressUiEvents_) return;
            int32_t idx = cbLang_.itemIndex();
            const auto &langs = i18n_.languages();
            if (idx >= 0 && static_cast<size_t>(idx) < langs.size()) {
                userChangedLanguage_ = true;
                applyLanguage(langs[static_cast<size_t>(idx)].code, true);
            }
        });
    }
    if (spDemoRate_) {
        spDemoRate_.onChange([this]() {
            if (shuttingDown_ || suppressUiEvents_) return;
            cfg_.demoSampleRateHz = static_cast<uint32_t>(std::clamp<int32_t>(spDemoRate_.value(), 10, 10000));
            if (currentUiSource_ == SourceKind::Demo && cbBaudOrPort_) {
                ScopedBoolGuard guard(suppressUiEvents_);
                cbBaudOrPort_.text(std::to_string(cfg_.demoSampleRateHz) + " Hz");
            }
        });
    }
    if (btnApplyFormat_) btnApplyFormat_.onClick([this]() { if (!shuttingDown_) onApplyFormatClicked(); });

    if (chkPeriodicSend_) {
        chkPeriodicSend_.onChange([this]() {
            if (shuttingDown_ || suppressUiEvents_ || !periodicTimer_) return;
            if (spPeriodicMs_) {
                int32_t iv = std::clamp<int32_t>(spPeriodicMs_.value(), 10, 60000);
                periodicTimer_.interval(iv);
            }
            periodicTimer_.enabled(chkPeriodicSend_.checked());
        });
    }
    if (spPeriodicMs_) {
        spPeriodicMs_.onChange([this]() {
            if (shuttingDown_ || suppressUiEvents_ || !periodicTimer_) return;
            periodicTimer_.interval(std::clamp<int32_t>(spPeriodicMs_.value(), 10, 60000));
        });
    }

    if (edLogFilter_) {
        edLogFilter_.onChange([this]() {
            if (shuttingDown_ || suppressUiEvents_) return;
            pendingFilterText_ = edLogFilter_.text();
            filterDirty_ = true;
            filterEditTime_ = std::chrono::steady_clock::now();
        });
    }
    if (cbLogMode_) {
        cbLogMode_.onChange([this]() {
            if (shuttingDown_ || suppressUiEvents_) return;
            int32_t idx = std::clamp<int32_t>(cbLogMode_.itemIndex(), 0, 2);
            logMode_ = static_cast<LogDisplayMode>(idx);
            cfg_.logDisplayMode = idx;
            if (logList_) logList_.invalidate();
        });
    }
    if (chkLogPause_) {
        chkLogPause_.onChange([this]() {
            if (shuttingDown_ || suppressUiEvents_) return;
            logPaused_ = chkLogPause_.checked();
            pausedLogSeq_ = logPaused_ ? engine_.logs().latestSeq() : 0u;
            lastLogCount_ = static_cast<size_t>(-1);
        });
    }
    if (btnLogClear_) {
        btnLogClear_.onClick([this]() {
            if (shuttingDown_) return;
            ScopedBoolGuard guard(suppressUiEvents_);
            engine_.logs().clear();
            logPaused_ = false;
            pausedLogSeq_ = 0;
            if (chkLogPause_) chkLogPause_.checked(false);
            lastLogSeq_ = 0;
            lastLogCount_ = 0;
            if (logList_) {
                logList_.itemCount(0);
                logList_.invalidate();
            }
        });
    }
    if (btnLogExport_) btnLogExport_.onClick([this]() { if (!shuttingDown_) onLogExportClicked(); });

    // Shared wheel-zoom handler bound on both PlotHostPanel and PlotCanvas so wheel zoom works on all OSes
    auto handlePlotWheel = [this](int32_t wheelDelta, uint32_t, int32_t, int32_t, bool &handled) {
        if (shuttingDown_ || wheelDelta == 0) return;
        double steps = (std::abs(wheelDelta) >= 60)
                           ? (static_cast<double>(wheelDelta) / 120.0)
                           : (static_cast<double>(wheelDelta) / 30.0);
        steps = std::clamp(steps, -20.0, 20.0);
        double factor = std::pow(0.82, steps);
        double scaled = std::clamp(static_cast<double>(view_.windowSamples) * factor, 100.0, 50000.0);
        view_.windowSamples = static_cast<uint32_t>(std::lround(scaled));
        cfg_.windowSamples = view_.windowSamples;
        clampPanOffset();
        syncWindowComboFromValue(view_.windowSamples);
        refreshPlotSurface();
        handled = true;
    };

    // Oscilloscope PaintBox & Mouse Interactions
    if (plotCanvas_) {
        plotCanvas_.onPaint([this]() {
            if (shuttingDown_) return;
            int32_t w = plotCanvas_.width();
            int32_t h = plotCanvas_.height();
            if (w <= 0 || h <= 0) return;
            refreshDpiScale();
            const ChannelSnapshot &src = view_.paused ? frozenSnap_ : liveSnap_;
            laz::Canvas cv = plotCanvas_.canvas();
            renderer_.render(cv, w, h, src, view_);
            ++fpsFrames_;
        });

        plotCanvas_.onMouseDown([this](int32_t button, uint32_t, int32_t x, int32_t) {
            if (shuttingDown_) return;
            if (plotHostPanel_) plotHostPanel_.focus();
            if (button == 0 && view_.paused) {
                draggingPlot_ = true;
                dragStartX_ = x;
                dragStartPan_ = view_.panOffsetFromEnd;
            }
        });

        plotCanvas_.onMouseUp([this](int32_t, uint32_t, int32_t, int32_t) {
            draggingPlot_ = false;
        });

        // Uses lazcpp v1.0.1+ fixed 3-argument onMouseMove!
        plotCanvas_.onMouseMove([this](uint32_t shift, int32_t x, int32_t y) {
            if (shuttingDown_) return;
            view_.cursorActive = true;
            view_.cursorX = x;
            view_.cursorY = y;
            if (draggingPlot_ && (shift & LAZ_SHIFT_LEFT) == 0u) {
                draggingPlot_ = false;
            }
            if (draggingPlot_ && view_.paused) {
                int32_t dx = x - dragStartX_;
                size_t deltaSamples = renderer_.pixelsToSamples(dx, plotCanvas_.width(), view_.windowSamples, view_.dpiScale);
                size_t maxPan = (frozenSnap_.sampleCount > view_.windowSamples)
                                    ? (frozenSnap_.sampleCount - view_.windowSamples)
                                    : 0u;
                if (dx > 0) {
                    // Drag right -> look earlier into history
                    view_.panOffsetFromEnd = std::min(maxPan, dragStartPan_ + deltaSamples);
                } else {
                    // Drag left -> move back toward latest
                    view_.panOffsetFromEnd = (dragStartPan_ > deltaSamples) ? (dragStartPan_ - deltaSamples) : 0u;
                }
            }
            // Coalesce high-frequency mouse moves via invalidate() instead of synchronous repaint()
            plotCanvas_.invalidate();
        });

        plotCanvas_.onEvent("OnMouseLeave", [this]() {
            if (shuttingDown_) return;
            if (view_.cursorActive || draggingPlot_) {
                view_.cursorActive = false;
                draggingPlot_ = false;
                refreshPlotSurface();
            }
        });

        plotCanvas_.onMouseWheel(handlePlotWheel);

        plotCanvas_.onDblClick([this]() {
            if (shuttingDown_) return;
            draggingPlot_ = false;
            view_.panOffsetFromEnd = 0;
            if (view_.paused) {
                view_.paused = false;
                setBtnCaption(btnPause_, i18n_.tr(StrId::BtnPause));
                size_t need = static_cast<size_t>(view_.windowSamples) + 64u;
                engine_.channels().snapshot(liveSnap_, need);
                updateStatusBar();
            }
            // Coalesce high-frequency mouse moves via invalidate() instead of synchronous repaint()
            plotCanvas_.invalidate();
        });
    }

    if (plotHostPanel_) {
        plotHostPanel_.onMouseWheel(handlePlotWheel);
    }
}

void MainController::syncWindowComboFromValue(uint32_t winSamples) {
    if (!cbWindow_) return;
    ScopedBoolGuard guard(suppressUiEvents_);
    int bestIdx = 3;
    uint32_t bestDiff = UINT32_MAX;
    for (int i = 0; i < static_cast<int>(sizeof(kWindowPresets) / sizeof(kWindowPresets[0])); ++i) {
        uint32_t d = (winSamples > kWindowPresets[i]) ? (winSamples - kWindowPresets[i]) : (kWindowPresets[i] - winSamples);
        if (d < bestDiff) {
            bestDiff = d;
            bestIdx = i;
        }
    }
    if (cbWindow_.itemIndex() != bestIdx) {
        cbWindow_.itemIndex(bestIdx);
    }
}

bool MainController::validateCurrentSourceFields(std::string &errOut) const {
    if (currentUiSource_ == SourceKind::Serial) {
        std::string port = cbPortOrHost_ ? cbPortOrHost_.text() : cfg_.serialPort;
        if (port.empty()) {
            errOut = i18n_.tr(StrId::ErrSerialPortEmpty);
            return false;
        }
        if (cbBaudOrPort_) {
            double b = 0.0;
            if (!floatfmt::parseFiniteDouble(cbBaudOrPort_.text(), b) || b < 300.0 || b > 12000000.0 || std::floor(b) != b) {
                errOut = i18n_.format(StrId::ErrInvalidBaudFmt, cbBaudOrPort_.text());
                return false;
            }
        }
    } else if (currentUiSource_ == SourceKind::TcpClient) {
        std::string host = cbPortOrHost_ ? cbPortOrHost_.text() : cfg_.netHost;
        if (host.empty()) {
            errOut = i18n_.tr(StrId::ErrTcpHostEmpty);
            return false;
        }
        if (cbBaudOrPort_) {
            double p = 0.0;
            if (!floatfmt::parseFiniteDouble(cbBaudOrPort_.text(), p) || p < 1.0 || p > 65535.0 || std::floor(p) != p) {
                errOut = i18n_.format(StrId::ErrInvalidTcpPortFmt, cbBaudOrPort_.text());
                return false;
            }
        }
    } else if (currentUiSource_ == SourceKind::Udp) {
        if (cbBaudOrPort_) {
            double p = 0.0;
            if (!floatfmt::parseFiniteDouble(cbBaudOrPort_.text(), p) || p < 0.0 || p > 65535.0 || std::floor(p) != p) {
                errOut = i18n_.format(StrId::ErrInvalidUdpPortFmt, cbBaudOrPort_.text());
                return false;
            }
        }
    }
    return true;
}

void MainController::persistCurrentSourceFields() {
    if (currentUiSource_ == SourceKind::Serial) {
        if (cbPortOrHost_) cfg_.serialPort = cbPortOrHost_.text();
        if (cbBaudOrPort_) {
            double b = 0.0;
            if (floatfmt::parseFiniteDouble(cbBaudOrPort_.text(), b) && b >= 300.0 && b <= 12000000.0) {
                cfg_.baudRate = static_cast<uint32_t>(b);
            }
        }
    } else if (currentUiSource_ == SourceKind::TcpClient) {
        if (cbPortOrHost_) cfg_.netHost = cbPortOrHost_.text();
        if (cbBaudOrPort_) {
            double p = 0.0;
            if (floatfmt::parseFiniteDouble(cbBaudOrPort_.text(), p) && p >= 1.0 && p <= 65535.0) {
                cfg_.netPort = static_cast<uint16_t>(p);
            }
        }
    } else if (currentUiSource_ == SourceKind::Udp) {
        if (cbBaudOrPort_) {
            double p = 0.0;
            if (floatfmt::parseFiniteDouble(cbBaudOrPort_.text(), p) && p >= 0.0 && p <= 65535.0) {
                cfg_.netPort = static_cast<uint16_t>(p);
            }
        }
    }
}

void MainController::refreshSerialPorts(bool preserveCurrentText) {
    auto ports = enumerateSerialPorts();
    if (!cbPortOrHost_) return;
    if (cbSource_ && cbSource_.itemIndex() != static_cast<int32_t>(SourceKind::Serial)) return;

    ScopedBoolGuard guard(suppressUiEvents_);
    std::string preferred = preserveCurrentText ? cbPortOrHost_.text() : cfg_.serialPort;
    cbPortOrHost_.items().clear();
    for (const auto &p : ports) {
        cbPortOrHost_.addItem(p.device);
    }
    if (!preferred.empty()) {
        cbPortOrHost_.text(preferred);
    } else if (!ports.empty()) {
        cbPortOrHost_.itemIndex(0);
    } else {
        cbPortOrHost_.text("");
    }
}

void MainController::updateSourceUiState() {
    ScopedBoolGuard guard(suppressUiEvents_);
    int32_t src = cbSource_ ? std::clamp<int32_t>(cbSource_.itemIndex(), 0, 3) : 0;
    currentUiSource_ = static_cast<SourceKind>(src);
    bool isSerial = (currentUiSource_ == SourceKind::Serial);
    bool isTcp = (currentUiSource_ == SourceKind::TcpClient);
    bool isUdp = (currentUiSource_ == SourceKind::Udp);

    if (btnRefreshPorts_) btnRefreshPorts_.enabled(isSerial);
    if (cbPortOrHost_) {
        cbPortOrHost_.enabled(isSerial || isTcp);
        if (isSerial) {
            refreshSerialPorts(false);
        } else if (isTcp) {
            cbPortOrHost_.items().clear();
            cbPortOrHost_.addItem("127.0.0.1");
            cbPortOrHost_.text(cfg_.netHost.empty() ? "127.0.0.1" : cfg_.netHost);
        } else if (isUdp) {
            cbPortOrHost_.items().clear();
            cbPortOrHost_.text(i18n_.tr(StrId::PlaceholderUdpListen));
        } else {
            cbPortOrHost_.items().clear();
            cbPortOrHost_.text(i18n_.tr(StrId::PlaceholderDemo));
        }
    }
    if (cbBaudOrPort_) {
        cbBaudOrPort_.enabled(isSerial || isTcp || isUdp);
        cbBaudOrPort_.items().clear();
        if (isSerial) {
            static const char *kBauds[] = {"9600", "19200", "38400", "57600", "115200", "230400", "460800", "921600"};
            for (const char *b : kBauds) cbBaudOrPort_.addItem(b);
            cbBaudOrPort_.text(std::to_string(cfg_.baudRate));
        } else if (isTcp || isUdp) {
            static const char *kPorts[] = {"5000", "8080", "9000", "12345"};
            for (const char *p : kPorts) cbBaudOrPort_.addItem(p);
            cbBaudOrPort_.text(std::to_string(cfg_.netPort));
        } else {
            cbBaudOrPort_.text(std::to_string(cfg_.demoSampleRateHz) + " Hz");
        }
    }
}

void MainController::loadConfigToUi() {
    ScopedBoolGuard guard(suppressUiEvents_);
    currentUiSource_ = cfg_.source;
    if (cbSource_) cbSource_.itemIndex(static_cast<int32_t>(cfg_.source));
    if (cbDataBits_) cbDataBits_.itemIndex(std::clamp<int32_t>(cfg_.dataBits - 5, 0, 3));
    if (cbParity_) cbParity_.itemIndex(std::clamp<int32_t>(cfg_.parity, 0, 2));
    if (cbStopBits_) cbStopBits_.itemIndex(cfg_.stopBits == 2 ? 1 : 0);
    if (chkDtr_) chkDtr_.checked(cfg_.dtr);
    if (chkRts_) chkRts_.checked(cfg_.rts);
    if (chkAutoReconnect_) chkAutoReconnect_.checked(cfg_.autoReconnect);
    if (edUdpPeerHost_) edUdpPeerHost_.text(cfg_.udpPeerHost);
    if (spUdpPeerPort_) spUdpPeerPort_.value(cfg_.udpPeerPort);
    if (spDemoChannels_) spDemoChannels_.value(cfg_.demoChannels);
    if (spDemoRate_) spDemoRate_.value(static_cast<int32_t>(cfg_.demoSampleRateHz));
    if (cbDemoWave_) cbDemoWave_.itemIndex(std::clamp(cfg_.demoWaveform, 0, 3));

    if (cbParserKind_) cbParserKind_.itemIndex(static_cast<int32_t>(cfg_.parser));
    if (chkAsciiHeader_) chkAsciiHeader_.checked(cfg_.asciiHeaderNames);
    if (cbBinType_) cbBinType_.itemIndex(static_cast<int32_t>(cfg_.binaryType));
    if (spBinChannels_) spBinChannels_.value(cfg_.binaryChannels);
    if (chkBigEndian_) chkBigEndian_.checked(cfg_.binaryBigEndian);
    if (edFrameHeader_) edFrameHeader_.text(cfg_.framedHeaderHex);
    if (cbFrameLenMode_) cbFrameLenMode_.itemIndex(static_cast<int32_t>(cfg_.framedLengthMode));
    if (cbFrameChecksum_) cbFrameChecksum_.itemIndex(static_cast<int32_t>(cfg_.framedChecksum));
    if (chkCsumIncLen_) chkCsumIncLen_.checked(cfg_.framedChecksumIncludesLen);

    view_.windowSamples = std::clamp<uint32_t>(cfg_.windowSamples, 100u, 50000u);
    view_.autoScaleY = cfg_.autoScaleY;
    view_.manualYMin = cfg_.yMin;
    view_.manualYMax = cfg_.yMax;
    view_.darkMode = cfg_.darkMode;

    syncWindowComboFromValue(view_.windowSamples);
    if (chkAutoY_) chkAutoY_.checked(cfg_.autoScaleY);
    if (edYMin_) { edYMin_.text(floatfmt::formatCompact(cfg_.yMin, 4)); edYMin_.enabled(!cfg_.autoScaleY); }
    if (edYMax_) { edYMax_.text(floatfmt::formatCompact(cfg_.yMax, 4)); edYMax_.enabled(!cfg_.autoScaleY); }

    logMode_ = static_cast<LogDisplayMode>(std::clamp(cfg_.logDisplayMode, 0, 2));
    if (cbLogMode_) cbLogMode_.itemIndex(static_cast<int32_t>(logMode_));
    if (spPeriodicMs_) spPeriodicMs_.value(static_cast<int32_t>(cfg_.periodicSendMs));

    for (size_t i = 0; i < kCommandSlotCount; ++i) {
        if (edCmdName_[i]) edCmdName_[i].text(cfg_.commands[i].name);
        if (edCmdData_[i]) edCmdData_[i].text(cfg_.commands[i].payload);
        if (chkCmdHex_[i]) chkCmdHex_[i].checked(cfg_.commands[i].isHex);
        if (cbCmdEol_[i]) {
            cbCmdEol_[i].itemIndex(static_cast<int32_t>(cfg_.commands[i].lineEnding));
            cbCmdEol_[i].enabled(!cfg_.commands[i].isHex);
        }
    }
}

void MainController::readUiToConfig() {
    persistCurrentSourceFields();
    if (cbSource_) cfg_.source = static_cast<SourceKind>(std::clamp<int32_t>(cbSource_.itemIndex(), 0, 3));
    currentUiSource_ = cfg_.source;

    if (cbDataBits_) cfg_.dataBits = static_cast<uint8_t>(std::clamp<int32_t>(cbDataBits_.itemIndex() + 5, 5, 8));
    if (cbParity_) cfg_.parity = static_cast<uint8_t>(std::clamp<int32_t>(cbParity_.itemIndex(), 0, 2));
    if (cbStopBits_) cfg_.stopBits = (cbStopBits_.itemIndex() == 1) ? 2 : 1;
    if (chkDtr_) cfg_.dtr = chkDtr_.checked();
    if (chkRts_) cfg_.rts = chkRts_.checked();
    if (chkAutoReconnect_) cfg_.autoReconnect = chkAutoReconnect_.checked();
    if (edUdpPeerHost_) cfg_.udpPeerHost = edUdpPeerHost_.text();
    if (spUdpPeerPort_) cfg_.udpPeerPort = static_cast<uint16_t>(std::clamp<int32_t>(spUdpPeerPort_.value(), 0, 65535));
    if (spDemoChannels_) cfg_.demoChannels = static_cast<uint8_t>(std::clamp<int32_t>(spDemoChannels_.value(), 1, 16));
    if (spDemoRate_) cfg_.demoSampleRateHz = static_cast<uint32_t>(std::clamp<int32_t>(spDemoRate_.value(), 10, 10000));
    if (cbDemoWave_) cfg_.demoWaveform = std::clamp<int32_t>(cbDemoWave_.itemIndex(), 0, 3);

    if (cbParserKind_) cfg_.parser = static_cast<ParserKind>(std::clamp<int32_t>(cbParserKind_.itemIndex(), 0, 2));
    if (chkAsciiHeader_) cfg_.asciiHeaderNames = chkAsciiHeader_.checked();
    if (cbBinType_) cfg_.binaryType = static_cast<BinaryValueType>(std::clamp<int32_t>(cbBinType_.itemIndex(), 0, 7));
    if (spBinChannels_) cfg_.binaryChannels = static_cast<uint8_t>(std::clamp<int32_t>(spBinChannels_.value(), 1, 16));
    if (chkBigEndian_) cfg_.binaryBigEndian = chkBigEndian_.checked();
    if (edFrameHeader_) cfg_.framedHeaderHex = edFrameHeader_.text();
    if (cbFrameLenMode_) cfg_.framedLengthMode = static_cast<FrameLengthMode>(std::clamp<int32_t>(cbFrameLenMode_.itemIndex(), 0, 2));
    if (cbFrameChecksum_) cfg_.framedChecksum = static_cast<FrameChecksumKind>(std::clamp<int32_t>(cbFrameChecksum_.itemIndex(), 0, 3));
    if (chkCsumIncLen_) cfg_.framedChecksumIncludesLen = chkCsumIncLen_.checked();

    if (spPeriodicMs_) cfg_.periodicSendMs = static_cast<uint32_t>(std::clamp<int32_t>(spPeriodicMs_.value(), 10, 60000));
    for (size_t i = 0; i < kCommandSlotCount; ++i) {
        if (edCmdName_[i]) cfg_.commands[i].name = edCmdName_[i].text();
        if (edCmdData_[i]) cfg_.commands[i].payload = edCmdData_[i].text();
        if (chkCmdHex_[i]) cfg_.commands[i].isHex = chkCmdHex_[i].checked();
        if (cbCmdEol_[i]) cfg_.commands[i].lineEnding = static_cast<LineEndingKind>(std::clamp<int32_t>(cbCmdEol_[i].itemIndex(), 0, 2));
    }
}

void MainController::applyTheme(bool dark, bool updateConfig) {
    view_.darkMode = dark;
    if (updateConfig) {
        cfg_.darkMode = dark;
    }
    // lazcpp v1.0.2 provides true native dark mode across all 5 backends (Win32, Cocoa, Qt5, Qt6, GTK2)
    form_.applyDarkTheme(dark);
    setBtnCaption(btnTheme_, i18n_.tr(dark ? StrId::BtnLightMode : StrId::BtnDarkMode));
    if (channelGrid_) channelGrid_.invalidate();
    refreshPlotSurface();
}

void MainController::populateLanguageCombo() {
    if (!cbLang_) return;
    ScopedBoolGuard guard(suppressUiEvents_);
    cbLang_.items().clear();
    for (const auto &lang : i18n_.languages()) {
        cbLang_.addItem(lang.nativeName);
    }
    cbLang_.itemIndex(static_cast<int32_t>(i18n_.currentIndex()));
}

void MainController::applyLanguage(const std::string &codeOrAuto, bool updateConfig) {
    std::string resolved = i18n_.setLanguage(codeOrAuto);
    if (updateConfig) {
        cfg_.language = resolved;
    }

    {
        ScopedBoolGuard guard(suppressUiEvents_);
        if (cbLang_) {
            cbLang_.itemIndex(static_cast<int32_t>(i18n_.currentIndex()));
        }

        // Window title & Top Connection Bar
        form_.caption(i18n_.tr(StrId::AppWindowTitle));
        setCompCaption(form_, "LblSource", i18n_.tr(StrId::LblSource));
        refreshComboItems(cbSource_, {
            i18n_.tr(StrId::SrcDemo),
            i18n_.tr(StrId::SrcSerial),
            i18n_.tr(StrId::SrcTcpClient),
            i18n_.tr(StrId::SrcUdp),
        });
        setCompCaption(form_, "LblEndpoint", i18n_.tr(StrId::LblEndpoint));
        if (cbPortOrHost_) {
            if (currentUiSource_ == SourceKind::Demo) {
                cbPortOrHost_.text(i18n_.tr(StrId::PlaceholderDemo));
            } else if (currentUiSource_ == SourceKind::Udp) {
                cbPortOrHost_.text(i18n_.tr(StrId::PlaceholderUdpListen));
            }
        }
        setBtnCaption(btnRefreshPorts_, i18n_.tr(StrId::BtnRefresh));
        setCompCaption(form_, "LblRateOrPort", i18n_.tr(StrId::LblRateOrPort));
        setBtnCaption(btnConnect_, i18n_.tr(engine_.isRunning() ? StrId::BtnDisconnect : StrId::BtnConnect));

        // Top Plot Bar
        setBtnCaption(btnPause_, i18n_.tr(view_.paused ? StrId::BtnResume : StrId::BtnPause));
        setCompCaption(form_, "LblWindow", i18n_.tr(StrId::LblWindow));
        setCompCaption(form_, "ChkAutoY", i18n_.tr(StrId::ChkAutoY));
        setCompCaption(form_, "LblYMin", i18n_.tr(StrId::LblYMin));
        setCompCaption(form_, "LblYMax", i18n_.tr(StrId::LblYMax));
        setBtnCaption(btnClear_, i18n_.tr(StrId::BtnClear));
        setBtnCaption(btnRecordCsv_, i18n_.tr(engine_.isRecording() ? StrId::BtnStopCsv : StrId::BtnRecordCsv));
        setBtnCaption(btnTheme_, i18n_.tr(view_.darkMode ? StrId::BtnLightMode : StrId::BtnDarkMode));

        // 4 Bottom TabSheet captions
        setCompCaption(form_, "TabFormat", i18n_.tr(StrId::TabFormat));
        setCompCaption(form_, "TabChannels", i18n_.tr(StrId::TabChannels));
        setCompCaption(form_, "TabCommands", i18n_.tr(StrId::TabCommands));
        setCompCaption(form_, "TabLog", i18n_.tr(StrId::TabLog));

        // Tab 0: Source Options
        setCompCaption(form_, "GrpSourceOpts", i18n_.tr(StrId::GrpSourceOpts));
        setCompCaption(form_, "LblDataBits", i18n_.tr(StrId::LblDataBits));
        setCompCaption(form_, "LblParity", i18n_.tr(StrId::LblParity));
        refreshComboItems(cbParity_, {
            i18n_.tr(StrId::ParityNone),
            i18n_.tr(StrId::ParityOdd),
            i18n_.tr(StrId::ParityEven),
        });
        setCompCaption(form_, "LblStopBits", i18n_.tr(StrId::LblStopBits));
        setCompCaption(form_, "ChkDtr", i18n_.tr(StrId::ChkDtr));
        setCompCaption(form_, "ChkRts", i18n_.tr(StrId::ChkRts));
        setCompCaption(form_, "ChkAutoReconnect", i18n_.tr(StrId::ChkAutoReconnect));
        setCompCaption(form_, "LblUdpPeer", i18n_.tr(StrId::LblUdpPeer));
        setCompCaption(form_, "LblUdpPeerPort", i18n_.tr(StrId::LblUdpPeerPort));
        setCompCaption(form_, "LblDemoCh", i18n_.tr(StrId::LblDemoCh));
        setCompCaption(form_, "LblDemoRate", i18n_.tr(StrId::LblDemoRate));
        setCompCaption(form_, "LblDemoWave", i18n_.tr(StrId::LblDemoWave));
        refreshComboItems(cbDemoWave_, {
            i18n_.tr(StrId::WaveSine),
            i18n_.tr(StrId::WaveSquare),
            i18n_.tr(StrId::WaveSawtooth),
            i18n_.tr(StrId::WavePidStep),
        });

        // Tab 0: Protocol & Parser
        setCompCaption(form_, "GrpParserOpts", i18n_.tr(StrId::GrpParserOpts));
        setCompCaption(form_, "LblParserKind", i18n_.tr(StrId::LblParserKind));
        refreshComboItems(cbParserKind_, {
            i18n_.tr(StrId::ParserAscii),
            i18n_.tr(StrId::ParserBinary),
            i18n_.tr(StrId::ParserFramed),
        });
        setCompCaption(form_, "ChkAsciiHeader", i18n_.tr(StrId::ChkAsciiHeader));
        setCompCaption(form_, "LblBinType", i18n_.tr(StrId::LblBinType));
        setCompCaption(form_, "LblBinCh", i18n_.tr(StrId::LblBinCh));
        setCompCaption(form_, "ChkBigEndian", i18n_.tr(StrId::ChkBigEndian));
        setCompCaption(form_, "LblFrameHdr", i18n_.tr(StrId::LblFrameHdr));
        setCompCaption(form_, "LblFrameLen", i18n_.tr(StrId::LblFrameLen));
        refreshComboItems(cbFrameLenMode_, {
            i18n_.tr(StrId::LenFixed),
            i18n_.tr(StrId::LenUInt8),
            i18n_.tr(StrId::LenUInt16Le),
        });
        setCompCaption(form_, "LblFrameCsum", i18n_.tr(StrId::LblFrameCsum));
        refreshComboItems(cbFrameChecksum_, {
            i18n_.tr(StrId::CsumNone),
            "Sum8",
            "XOR8",
            "CRC8-MAXIM",
        });
        setCompCaption(form_, "ChkCsumIncLen", i18n_.tr(StrId::ChkCsumIncLen));
        setBtnCaption(btnApplyFormat_, i18n_.tr(StrId::BtnApplyFormat));

        // Tab 1: Channels & Stats column headers
        if (channelGrid_) {
            channelGrid_.cell(0, 0, i18n_.tr(StrId::ColChannel));
            channelGrid_.cell(1, 0, i18n_.tr(StrId::ColVisible));
            channelGrid_.cell(2, 0, i18n_.tr(StrId::ColColor));
            channelGrid_.cell(3, 0, i18n_.tr(StrId::ColLatest));
            channelGrid_.cell(4, 0, i18n_.tr(StrId::ColMin));
            channelGrid_.cell(5, 0, i18n_.tr(StrId::ColMax));
            channelGrid_.cell(6, 0, i18n_.tr(StrId::ColMean));
            channelGrid_.invalidate();
        }

        // Tab 2: Quick Commands
        setCompCaption(form_, "ChkPeriodicSend", i18n_.tr(StrId::ChkPeriodicSend));
        setCompCaption(form_, "LblPeriodicSlot", i18n_.tr(StrId::LblPeriodicSlot));
        std::vector<std::string> slotLabels;
        slotLabels.reserve(kCommandSlotCount);
        for (size_t i = 0; i < kCommandSlotCount; ++i) {
            slotLabels.push_back(i18n_.format(StrId::SlotLabelFmt, std::to_string(i + 1)));
        }
        refreshComboItems(cbPeriodicSlot_, slotLabels);
        setCompCaption(form_, "LblPeriodicMs", i18n_.tr(StrId::LblPeriodicMs));
        std::vector<std::string> eolItems = {i18n_.tr(StrId::EolNone), "LF", "CRLF"};
        const std::string &sendLabel = i18n_.tr(StrId::BtnSend);
        for (size_t i = 0; i < kCommandSlotCount; ++i) {
            refreshComboItems(cbCmdEol_[i], eolItems);
            setBtnCaption(btnCmdSend_[i], sendLabel);
        }

        // Tab 3: Packet Log
        setCompCaption(form_, "LblLogFilter", i18n_.tr(StrId::LblLogFilter));
        setCompCaption(form_, "LblLogMode", i18n_.tr(StrId::LblLogMode));
        refreshComboItems(cbLogMode_, {
            i18n_.tr(StrId::LogModeAscii),
            i18n_.tr(StrId::LogModeHex),
            i18n_.tr(StrId::LogModeMixed),
        });
        setCompCaption(form_, "ChkLogPause", i18n_.tr(StrId::ChkLogPause));
        setBtnCaption(btnLogClear_, i18n_.tr(StrId::BtnLogClear));
        setBtnCaption(btnLogExport_, i18n_.tr(StrId::BtnLogExport));
        if (logColTime_) LAZ_INVOKE(laz_prop_set_str, logColTime_, "Caption", i18n_.trc(StrId::ColLogTime));
        if (logColDir_) LAZ_INVOKE(laz_prop_set_str, logColDir_, "Caption", i18n_.trc(StrId::ColLogDir));
        if (logColPayload_) LAZ_INVOKE(laz_prop_set_str, logColPayload_, "Caption", i18n_.trc(StrId::ColLogPayload));

        // Refresh standard status banner text cleanly on live switch
        if (bannerKind_ == BannerKind::Idle) {
            statusBanner_ = i18n_.tr(StrId::StatusIdle);
        } else if (bannerKind_ == BannerKind::Disconnected) {
            statusBanner_ = i18n_.tr(StrId::StatusDisconnected);
        } else if (bannerKind_ == BannerKind::Connected && engine_.isRunning()) {
            statusBanner_ = i18n_.format(StrId::StatusConnectedFmt, engine_.transportDescription());
        } else if (bannerKind_ == BannerKind::AppliedFormat && engine_.isRunning()) {
            statusBanner_ = i18n_.format(StrId::StatusAppliedFormatFmt, engine_.transportDescription());
        } else if (bannerKind_ == BannerKind::FormatUpdated) {
            statusBanner_ = i18n_.tr(StrId::StatusFormatUpdated);
        }
    }

    updateStatusBar();
    refreshPlotSurface();
}

void MainController::onConnectClicked() {
    ++statusEpoch_;
    if (engine_.isRunning()) {
        {
            ScopedBoolGuard syncGuard(inSyncEngineOp_);
            engine_.stop();
        }
        setBtnCaption(btnConnect_, i18n_.tr(StrId::BtnConnect));
        bannerKind_ = BannerKind::Disconnected;
        statusBanner_ = i18n_.tr(StrId::StatusDisconnected);
        updateStatusBar();
        return;
    }

    std::string valErr;
    if (!validateCurrentSourceFields(valErr)) {
        bannerKind_ = BannerKind::Custom;
        statusBanner_ = i18n_.format(StrId::StatusInvalidSettingsFmt, valErr);
        updateStatusBar();
        if (!opts_.inspectMode) {
            laz::Application::showMessage(i18n_.format(StrId::MsgInvalidSettingsFmt, valErr));
        }
        return;
    }

    readUiToConfig();
    std::string err;
    bool started = false;
    {
        ScopedBoolGuard syncGuard(inSyncEngineOp_);
        started = engine_.startFromConfig(cfg_, &err);
    }
    if (!started) {
        if (err.empty()) err = i18n_.tr(StrId::ErrTransportOpenFallback);
        setBtnCaption(btnConnect_, i18n_.tr(StrId::BtnConnect));
        bannerKind_ = BannerKind::Custom;
        statusBanner_ = i18n_.format(StrId::StatusConnectFailedFmt, err);
        updateStatusBar();
        if (!opts_.inspectMode) {
            laz::Application::showMessage(i18n_.format(StrId::MsgConnectFailedFmt, err));
        }
        return;
    }

    setBtnCaption(btnConnect_, i18n_.tr(StrId::BtnDisconnect));
    bannerKind_ = BannerKind::Connected;
    statusBanner_ = i18n_.format(StrId::StatusConnectedFmt, engine_.transportDescription());
    updateStatusBar();
}

void MainController::onApplyFormatClicked() {
    ++statusEpoch_;
    std::string valErr;
    if (!validateCurrentSourceFields(valErr)) {
        bannerKind_ = BannerKind::Custom;
        statusBanner_ = i18n_.format(StrId::StatusInvalidSettingsFmt, valErr);
        updateStatusBar();
        if (!opts_.inspectMode) {
            laz::Application::showMessage(i18n_.format(StrId::MsgInvalidSettingsFmt, valErr));
        }
        return;
    }

    readUiToConfig();
    if (engine_.isRunning()) {
        std::string err;
        bool restarted = false;
        {
            ScopedBoolGuard syncGuard(inSyncEngineOp_);
            engine_.stop();
            restarted = engine_.startFromConfig(cfg_, &err);
        }
        if (restarted) {
            setBtnCaption(btnConnect_, i18n_.tr(StrId::BtnDisconnect));
            bannerKind_ = BannerKind::AppliedFormat;
            statusBanner_ = i18n_.format(StrId::StatusAppliedFormatFmt, engine_.transportDescription());
        } else {
            if (err.empty()) err = i18n_.tr(StrId::ErrTransportReopenFallback);
            setBtnCaption(btnConnect_, i18n_.tr(StrId::BtnConnect));
            bannerKind_ = BannerKind::Custom;
            statusBanner_ = i18n_.format(StrId::StatusReconnectFailedFmt, err);
        }
    } else {
        bannerKind_ = BannerKind::FormatUpdated;
        statusBanner_ = i18n_.tr(StrId::StatusFormatUpdated);
    }
    updateStatusBar();
}

void MainController::onPauseClicked() {
    draggingPlot_ = false;
    if (!view_.paused) {
        // Copy-on-Pause full 65,536-pt snapshot isolated from live acquisition
        engine_.channels().snapshot(frozenSnap_);
        view_.paused = true;
        view_.panOffsetFromEnd = 0;
        setBtnCaption(btnPause_, i18n_.tr(StrId::BtnResume));
    } else {
        view_.paused = false;
        view_.panOffsetFromEnd = 0;
        setBtnCaption(btnPause_, i18n_.tr(StrId::BtnPause));
        size_t need = static_cast<size_t>(view_.windowSamples) + 64u;
        engine_.channels().snapshot(liveSnap_, need);
    }
    updateStatusBar();
    refreshPlotSurface();
}

void MainController::onClearClicked() {
    ScopedBoolGuard guard(suppressUiEvents_);
    engine_.clearData();
    engine_.channels().snapshot(liveSnap_, 0);
    engine_.channels().snapshot(frozenSnap_, 0);
    draggingPlot_ = false;
    view_.panOffsetFromEnd = 0;
    logPaused_ = false;
    pausedLogSeq_ = 0;
    if (chkLogPause_) chkLogPause_.checked(false);
    lastLogSeq_ = 0;
    lastLogCount_ = 0;
    if (logList_) {
        logList_.itemCount(0);
        logList_.invalidate();
    }
    updateChannelGridStats();
    updateStatusBar();
    refreshPlotSurface();
}

std::string MainController::openSaveFileDialog(const std::string &title,
                                               const std::string &filter,
                                               const std::string &defaultExt,
                                               const std::string &defaultFile) {
    // Owner = nullptr + RAII Owned<Widget> prevents leak on exception and double-free if form closes during modal loop
    laz::Owned<laz::Widget> dlg(LAZ_INVOKE(laz_create, "TSaveDialog", nullptr));
    if (!dlg) return {};
    dlg->setStr("Title", title)
        .setStr("Filter", filter)
        .setStr("DefaultExt", defaultExt)
        .setStr("FileName", defaultFile);
    std::string chosen;
    if (LAZ_INVOKE(laz_dialog_execute, dlg.raw()) != 0) {
        chosen = dlg->getStr("FileName");
    }
    return chosen;
}

void MainController::onRecordCsvClicked() {
    if (engine_.isRecording()) {
        engine_.stopRecording();
        uiWasRecording_ = false;
        setBtnCaption(btnRecordCsv_, i18n_.tr(StrId::BtnRecordCsv));
        updateStatusBar();
        return;
    }

    std::string file = openSaveFileDialog(i18n_.tr(StrId::DlgSaveCsvTitle),
                                          i18n_.tr(StrId::DlgSaveCsvFilter),
                                          "csv", "lazplot_capture.csv");
    if (shuttingDown_ || file.empty()) return;

    std::string err;
    if (!engine_.startRecording(file, &err)) {
        laz::Application::showMessage(i18n_.format(StrId::MsgCsvStartFailedFmt, err));
        return;
    }
    uiWasRecording_ = true;
    setBtnCaption(btnRecordCsv_, i18n_.tr(StrId::BtnStopCsv));
    updateStatusBar();
}

void MainController::onSendCommandSlot(size_t idx) {
    if (idx >= kCommandSlotCount) return;
    CommandSlot slot = cfg_.commands[idx];
    if (edCmdName_[idx]) slot.name = edCmdName_[idx].text();
    if (edCmdData_[idx]) slot.payload = edCmdData_[idx].text();
    if (chkCmdHex_[idx]) slot.isHex = chkCmdHex_[idx].checked();
    if (cbCmdEol_[idx]) {
        slot.lineEnding = static_cast<LineEndingKind>(std::clamp<int32_t>(cbCmdEol_[idx].itemIndex(), 0, 2));
    }
    cfg_.commands[idx] = slot;

    if (!engine_.isRunning()) {
        ++statusEpoch_;
        bannerKind_ = BannerKind::TxError;
        statusBanner_ = i18n_.format(StrId::StatusTxErrorFmt, i18n_.tr(StrId::ErrNotConnected));
        updateStatusBar();
        return;
    }

    std::string err;
    if (!engine_.sendCommand(slot, &err)) {
        ++statusEpoch_;
        bannerKind_ = BannerKind::TxError;
        statusBanner_ = i18n_.format(StrId::StatusTxErrorFmt, err);
        updateStatusBar();
    } else if (bannerKind_ == BannerKind::TxError) {
        ++statusEpoch_;
        if (engine_.isRunning()) {
            bannerKind_ = BannerKind::Connected;
            statusBanner_ = i18n_.format(StrId::StatusConnectedFmt, engine_.transportDescription());
        } else {
            bannerKind_ = BannerKind::Idle;
            statusBanner_ = i18n_.tr(StrId::StatusIdle);
        }
        updateStatusBar();
    }
}

void MainController::onPeriodicTick() {
    if (shuttingDown_ || !engine_.isRunning() || !cbPeriodicSlot_) return;
    int32_t idx = std::clamp<int32_t>(cbPeriodicSlot_.itemIndex(), 0, static_cast<int32_t>(kCommandSlotCount - 1));
    onSendCommandSlot(static_cast<size_t>(idx));
}

void MainController::onLogExportClicked() {
    if (filterDirty_) {
        engine_.logs().setFilter(pendingFilterText_);
        filterDirty_ = false;
        lastLogCount_ = static_cast<size_t>(-1);
    }

    std::string file = openSaveFileDialog(i18n_.tr(StrId::DlgExportLogTitle),
                                          i18n_.tr(StrId::DlgExportLogFilter),
                                          "txt", "lazplot_log.txt");
    if (shuttingDown_ || file.empty()) return;

    std::vector<LogEntryView> rows;
    if (!(logPaused_ && pausedLogSeq_ == 0)) {
        uint64_t maxSeq = logPaused_ ? pausedLogSeq_ : 0u;
        engine_.logs().copyAllOldestFirst(rows, maxSeq);
    }
    std::ofstream ofs(pathutil::utf8ToPath(file), std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        laz::Application::showMessage(i18n_.format(StrId::MsgLogOpenFailedFmt, file));
        return;
    }
    ofs.imbue(std::locale::classic());
    for (const auto &r : rows) {
        ofs << r.seq << '\t' << formatTimestampMs(r.tsMs) << '\t'
            << LogStore::directionLabel(r.dir) << '\t'
            << LogStore::formatPayload(r.payload.data(), r.payload.size(), logMode_) << '\n';
    }
    ofs.flush();
    if (!ofs.good()) {
        ++statusEpoch_;
        bannerKind_ = BannerKind::Custom;
        statusBanner_ = i18n_.tr(StrId::StatusLogExportFailed);
        updateStatusBar();
        laz::Application::showMessage(i18n_.format(StrId::MsgLogWriteFailedFmt, file));
        return;
    }
    ++statusEpoch_;
    bannerKind_ = BannerKind::Custom;
    statusBanner_ = i18n_.format(StrId::StatusLogExportedFmt, std::to_string(rows.size()));
    updateStatusBar();
}

void MainController::refreshPlotSurface() {
    if (!plotCanvas_ || shuttingDown_) return;
#ifdef __APPLE__
    // On macOS Cocoa, invalidate() coalesces cleanly with CoreAnimation vsync
    plotCanvas_.invalidate();
#else
    plotCanvas_.repaint();
#endif
}

void MainController::updateChannelGridStats() {
    if (!channelGrid_) return;
    const auto &meta = view_.paused ? frozenSnap_.meta : liveSnap_.meta;
    for (size_t ch = 0; ch < kMaxChannels; ++ch) {
        int32_t row = static_cast<int32_t>(ch + 1);
        const auto &m = meta[ch];
        channelGrid_.cell(0, row, m.name);
        channelGrid_.cell(1, row, m.enabled ? "[x]" : "[ ]");
        channelGrid_.cell(2, row, "");
        if (m.hasData) {
            channelGrid_.cell(3, row, floatfmt::formatCompact(m.latest, 4));
            channelGrid_.cell(4, row, floatfmt::formatCompact(m.minVal, 4));
            channelGrid_.cell(5, row, floatfmt::formatCompact(m.maxVal, 4));
            channelGrid_.cell(6, row, floatfmt::formatCompact(m.meanVal, 4));
        } else {
            channelGrid_.cell(3, row, "-");
            channelGrid_.cell(4, row, "-");
            channelGrid_.cell(5, row, "-");
            channelGrid_.cell(6, row, "-");
        }
    }
}

void MainController::updateStatusBar() {
    auto st = engine_.stats();
    setPanelText(statusConnPanel_, statusBanner_);

    std::string rateStr = std::to_string(static_cast<uint64_t>(std::round(st.samplesPerSec))) + " sps | " +
                          floatfmt::formatCompact(st.bytesPerSec / 1024.0, 1) + " KB/s";
    setPanelText(statusRatePanel_, rateStr);

    std::string csvStr = engine_.isRecording()
                             ? ("CSV: " + std::to_string(st.csvWritten) +
                                (st.csvDropped > 0 ? i18n_.format(StrId::StatusCsvDropFmt, std::to_string(st.csvDropped)) : ""))
                             : i18n_.tr(StrId::StatusCsvOff);
    std::string logStr = i18n_.format(StrId::StatusFramesFmt,
                                      std::to_string(st.validFrames),
                                      std::to_string(st.badFrames)) + csvStr;
    setPanelText(statusLogPanel_, logStr);

    std::string fpsStr = floatfmt::formatCompact(measuredFps_, 0) + " FPS" +
                         (view_.paused ? i18n_.tr(StrId::StatusPausedTag) : "");
    setPanelText(statusFpsPanel_, fpsStr);
}

void MainController::onUiTick() {
    if (shuttingDown_) return;
    ++uiTickCounter_;

    // Surface background CSV disk-write failure immediately
    if (uiWasRecording_ && !engine_.isRecording()) {
        uiWasRecording_ = false;
        setBtnCaption(btnRecordCsv_, i18n_.tr(StrId::BtnRecordCsv));
        std::string recErr = engine_.recorder().lastError();
        ++statusEpoch_;
        bannerKind_ = BannerKind::Custom;
        statusBanner_ = recErr.empty() ? i18n_.tr(StrId::StatusCsvStopped) : i18n_.format(StrId::StatusCsvErrorFmt, recErr);
        updateStatusBar();
        if (!recErr.empty() && !opts_.inspectMode) {
            laz::Application::showMessage(i18n_.format(StrId::MsgCsvWriteFailedFmt, recErr));
        }
    }

    // Apply debounced packet log filter (150 ms) so typing stays responsive at 500k rows
    if (filterDirty_) {
        auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - filterEditTime_)
                             .count();
        if (elapsedMs >= 150) {
            engine_.logs().setFilter(pendingFilterText_);
            filterDirty_ = false;
            lastLogSeq_ = 0;
            lastLogCount_ = static_cast<size_t>(-1);
        }
    }

    // Update live plot snapshot & repaint when not paused
    if (!view_.paused) {
        size_t need = static_cast<size_t>(view_.windowSamples) + 64u;
        engine_.channels().snapshot(liveSnap_, need);
        refreshPlotSurface();
    }

    // Update virtual OwnerData ListView (newest-first, capped on GTK2)
    if (logList_) {
        uint64_t curSeq = engine_.logs().latestSeq();
        size_t vis = 0;
        if (!(logPaused_ && pausedLogSeq_ == 0)) {
            uint64_t maxSeq = logPaused_ ? pausedLogSeq_ : 0u;
            vis = std::min(engine_.logs().visibleCount(maxSeq), maxLogRows_);
        }
        if (vis != lastLogCount_) {
            logList_.itemCount(static_cast<int32_t>(vis));
            lastLogCount_ = vis;
            lastLogSeq_ = curSeq;
            logList_.invalidate();
        } else if (!logPaused_ && curSeq != lastLogSeq_) {
            // Even when ring is full (itemCount constant at 500k), invalidate when new packets arrive
            lastLogSeq_ = curSeq;
            logList_.invalidate();
        }
    }

    // Update channel statistics table & status bar at ~5 Hz
    if ((uiTickCounter_ % 12u) == 0u) {
        auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - fpsWindowStart_).count();
        if (dt >= 0.4) {
            measuredFps_ = static_cast<double>(fpsFrames_) / dt;
            fpsFrames_ = 0;
            fpsWindowStart_ = now;
        }
        updateChannelGridStats();
        updateStatusBar();
    }
}

int MainController::runInspect() {
    namespace fs = std::filesystem;

    // Populate deterministic 4-channel telemetry so all 4 tabs & oscilloscope look rich and reproducible
    DemoConfig dc;
    dc.channels = 4;
    dc.sampleRateHz = 200;
    dc.waveform = 3; // Noisy PID Step (visually rich multi-channel curves!)
    dc.outputFormat = ParserKind::Ascii;
    dc.emitHeaderLine = true;

    auto burst = generateDemoBurstBytes(dc, 1200);
    auto parser = createAsciiParser(true);
    engine_.injectBytes(*parser, burst.data(), burst.size(), 1700000000000LL);
    engine_.channels().snapshot(liveSnap_, 2000);

    view_.windowSamples = 1000;
    syncWindowComboFromValue(1000);
    bannerKind_ = BannerKind::Custom;
    statusBanner_ = i18n_.format(StrId::StatusConnectedFmt, "Demo (4ch @ 200 Hz)");
    measuredFps_ = 60.0;
    updateChannelGridStats();
    updateStatusBar();
    if (logList_) {
        size_t vis = std::min(engine_.logs().visibleCount(0), maxLogRows_);
        logList_.itemCount(static_cast<int32_t>(vis));
        lastLogCount_ = vis;
        lastLogSeq_ = engine_.logs().latestSeq();
    }

#ifndef _WIN32
    form_.setStr("Position", "poDesigned").left(40).top(40);
#endif
    form_.show();
    app_.processMessages();

    // Place deterministic crosshair inside plot canvas to verify tooltip & marker rendering
    if (plotCanvas_) {
        refreshDpiScale();
        PlotRect pr = renderer_.computePlotRect(plotCanvas_.width(), plotCanvas_.height(), view_.dpiScale);
        view_.cursorActive = true;
        view_.cursorX = pr.left + (pr.width() * 58) / 100;
        view_.cursorY = pr.top + (pr.height() * 36) / 100;
        refreshPlotSurface();
        app_.processMessages();
    }

    if (!opts_.inspectOutDir.empty()) {
        std::error_code ec;
        fs::create_directories(pathutil::utf8ToPath(opts_.inspectOutDir), ec);
    }

    int totalIssues = 0;
    for (int tab = 0; tab < 4; ++tab) {
        if (bottomPages_) {
            bottomPages_.setInt("TabIndex", tab);
        }
        app_.processMessages();
        refreshPlotSurface();
        app_.processMessages();

        auto rep = laz::inspect::checkLayout(form_);
        std::printf("=== Tab %d ===\n%s", tab, rep.toText().c_str());
        std::fflush(stdout);
        if (!rep.ok()) {
            totalIssues += static_cast<int>(rep.issues.size());
        }
        if (!opts_.inspectOutDir.empty()) {
            std::string pngPath = pathutil::pathToUtf8(
                pathutil::utf8ToPath(opts_.inspectOutDir) / ("tab" + std::to_string(tab) + ".png"));
            if (!laz::inspect::capturePng(form_, pngPath)) {
                std::fprintf(stderr, "ERROR: capturePng failed -> %s\n", pngPath.c_str());
                ++totalIssues;
            } else {
                std::printf("CAPTURED: %s\n", pngPath.c_str());
                std::fflush(stdout);
            }
        }
    }

    form_.hide();
    return (totalIssues == 0) ? 0 : 1;
}

} // namespace lazplot
