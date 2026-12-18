#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lazplot {

enum class StrId : uint16_t {
    // Window & Top Connection Bar
    AppWindowTitle = 0,
    LblSource,
    SrcDemo,
    SrcSerial,
    SrcTcpClient,
    SrcUdp,
    LblEndpoint,
    PlaceholderDemo,
    PlaceholderUdpListen,
    BtnRefresh,
    LblRateOrPort,
    BtnConnect,
    BtnDisconnect,

    // Top Plot Bar
    BtnPause,
    BtnResume,
    LblWindow,
    ChkAutoY,
    LblYMin,
    LblYMax,
    BtnClear,
    BtnRecordCsv,
    BtnStopCsv,
    BtnDarkMode,
    BtnLightMode,

    // Bottom Tabs
    TabFormat,
    TabChannels,
    TabCommands,
    TabLog,

    // Tab 0: Source Options
    GrpSourceOpts,
    LblDataBits,
    LblParity,
    ParityNone,
    ParityOdd,
    ParityEven,
    LblStopBits,
    ChkDtr,
    ChkRts,
    ChkAutoReconnect,
    LblUdpPeer,
    LblUdpPeerPort,
    LblDemoCh,
    LblDemoRate,
    LblDemoWave,
    WaveSine,
    WaveSquare,
    WaveSawtooth,
    WavePidStep,

    // Tab 0: Protocol & Parser
    GrpParserOpts,
    LblParserKind,
    ParserAscii,
    ParserBinary,
    ParserFramed,
    ChkAsciiHeader,
    LblBinType,
    LblBinCh,
    ChkBigEndian,
    LblFrameHdr,
    LblFrameLen,
    LenFixed,
    LenUInt8,
    LenUInt16Le,
    LblFrameCsum,
    CsumNone,
    ChkCsumIncLen,
    BtnApplyFormat,

    // Tab 1: Channels & Stats
    ColChannel,
    ColVisible,
    ColColor,
    ColLatest,
    ColMin,
    ColMax,
    ColMean,

    // Tab 2: Quick Commands
    ChkPeriodicSend,
    LblPeriodicSlot,
    SlotLabelFmt, // "Slot {0}"
    LblPeriodicMs,
    EolNone,
    BtnSend,

    // Tab 3: Packet Log
    LblLogFilter,
    LblLogMode,
    LogModeAscii,
    LogModeHex,
    LogModeMixed,
    ChkLogPause,
    BtnLogClear,
    BtnLogExport,
    ColLogTime,
    ColLogDir,
    ColLogPayload,

    // Plot Renderer Overlays
    BadgeLive,
    BadgePaused,
    PlotWaitingHint,
    PlotSampleFmt, // "Sample #{0}"

    // Status Bar & Runtime Messages
    StatusIdle,
    StatusConnectedFmt,      // "Connected: {0}"
    StatusDisconnected,
    StatusConnectFailedFmt,  // "Connect failed: {0}"
    StatusReconnectFailedFmt,// "Reconnect failed: {0}"
    StatusAppliedFormatFmt,  // "Applied format: {0}"
    StatusFormatUpdated,
    StatusInvalidSettingsFmt,// "Invalid settings: {0}"
    StatusTxErrorFmt,        // "TX error: {0}"
    StatusCsvStopped,
    StatusCsvErrorFmt,       // "CSV error: {0}"
    StatusLogExportFailed,
    StatusLogExportedFmt,    // "Exported {0} log rows"
    StatusFramesFmt,         // "Frames: {0} | Bad: {1} | "
    StatusCsvOff,
    StatusCsvDropFmt,        // " (drop {0})"
    StatusPausedTag,         // " [PAUSED]"

    // Dialogs & Validation Messages
    DlgSaveCsvTitle,
    DlgSaveCsvFilter,
    DlgExportLogTitle,
    DlgExportLogFilter,
    MsgInvalidSettingsFmt,   // "Invalid connection settings:\n{0}"
    MsgConnectFailedFmt,     // "Connection failed:\n{0}"
    MsgCsvStartFailedFmt,    // "Failed to start CSV recording:\n{0}"
    MsgCsvWriteFailedFmt,    // "CSV recording stopped due to write error:\n{0}"
    MsgLogOpenFailedFmt,     // "Failed to open log export file:\n{0}"
    MsgLogWriteFailedFmt,    // "Failed while writing log export file:\n{0}"
    ErrSerialPortEmpty,
    ErrInvalidBaudFmt,       // "Invalid baud rate '{0}' (300..12000000)"
    ErrTcpHostEmpty,
    ErrInvalidTcpPortFmt,    // "Invalid TCP port '{0}' (1..65535)"
    ErrInvalidUdpPortFmt,    // "Invalid UDP port '{0}' (0..65535)"
    ErrNotConnected,
    ErrTransportOpenFallback,
    ErrTransportReopenFallback,

    Count
};

constexpr size_t kStrIdCount = static_cast<size_t>(StrId::Count);

struct LanguageInfo {
    std::string code;
    std::string nativeName;
    bool builtIn = false;
};

// Zero-dependency UTF-8 internationalization engine:
// - 9 built-in languages baked into the single-file binary (en, zh-CN, zh-TW, ja, ko, de, fr, es, ru)
// - Automatic external lang/*.ini discovery (overrides built-in or adds new languages dynamically)
// - Safe {0}/{1} placeholder formatting (immune to printf format-string vulnerabilities)
// - O(1) lookup with automatic English fallback for any missing external key
class I18n {
public:
    I18n();

    void loadExternalDirectory(const std::string &dirUtf8);
    bool loadExternalFile(const std::string &fileUtf8);

    std::string resolveLanguageCode(const std::string &requested) const;
    std::string resolveLocaleList(std::string_view colonSeparated) const;
    std::string setLanguage(const std::string &codeOrAuto);

    const std::string &currentCode() const noexcept { return activeCode_; }
    size_t currentIndex() const noexcept { return activeIndex_; }
    const std::vector<LanguageInfo> &languages() const noexcept { return languages_; }
    bool hasOwnTranslation(size_t langIndex, StrId id) const noexcept;

    const std::string &tr(StrId id) const noexcept;
    const char *trc(StrId id) const noexcept { return tr(id).c_str(); }

    std::string format(StrId id, const std::string &arg0) const;
    std::string format(StrId id, const std::string &arg0, const std::string &arg1) const;

    static std::string dumpTemplateIni();
    static std::vector<std::string> detectSystemLocales();
    static std::string detectSystemLocale();
    static std::string normalizeLocaleTag(std::string_view raw);

    static const char *keyOf(StrId id) noexcept;
    static bool parseKey(std::string_view key, StrId &out) noexcept;

private:
    struct Pack {
        LanguageInfo info;
        std::array<std::string, kStrIdCount> strings;
    };

    int findPackIndexCaseInsensitive(std::string_view code) const noexcept;
    void rebuildInfoList();

    std::vector<Pack> packs_;
    std::vector<LanguageInfo> languages_;
    size_t activeIndex_ = 0;
    std::string activeCode_ = "en";
};

} // namespace lazplot
