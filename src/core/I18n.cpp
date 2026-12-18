#include "core/I18n.hpp"
#include "core/FloatFormat.hpp"
#include "core/PathUtil.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace lazplot {

namespace {

constexpr std::array<const char *, kStrIdCount> kKeys = {{
    "app.window_title",
    "lbl.source",
    "src.demo",
    "src.serial",
    "src.tcp_client",
    "src.udp",
    "lbl.endpoint",
    "placeholder.demo",
    "placeholder.udp_listen",
    "btn.refresh",
    "lbl.rate_or_port",
    "btn.connect",
    "btn.disconnect",

    "btn.pause",
    "btn.resume",
    "lbl.window",
    "chk.auto_y",
    "lbl.y_min",
    "lbl.y_max",
    "btn.clear",
    "btn.record_csv",
    "btn.stop_csv",
    "btn.dark_mode",
    "btn.light_mode",

    "tab.format",
    "tab.channels",
    "tab.commands",
    "tab.log",

    "grp.source_opts",
    "lbl.data_bits",
    "lbl.parity",
    "parity.none",
    "parity.odd",
    "parity.even",
    "lbl.stop_bits",
    "chk.dtr",
    "chk.rts",
    "chk.auto_reconnect",
    "lbl.udp_peer",
    "lbl.udp_peer_port",
    "lbl.demo_ch",
    "lbl.demo_rate",
    "lbl.demo_wave",
    "wave.sine",
    "wave.square",
    "wave.sawtooth",
    "wave.pid_step",

    "grp.parser_opts",
    "lbl.parser_kind",
    "parser.ascii",
    "parser.binary",
    "parser.framed",
    "chk.ascii_header",
    "lbl.bin_type",
    "lbl.bin_ch",
    "chk.big_endian",
    "lbl.frame_hdr",
    "lbl.frame_len",
    "len.fixed",
    "len.uint8",
    "len.uint16_le",
    "lbl.frame_csum",
    "csum.none",
    "chk.csum_inc_len",
    "btn.apply_format",

    "col.channel",
    "col.visible",
    "col.color",
    "col.latest",
    "col.min",
    "col.max",
    "col.mean",

    "chk.periodic_send",
    "lbl.periodic_slot",
    "slot.label_fmt",
    "lbl.periodic_ms",
    "eol.none",
    "btn.send",

    "lbl.log_filter",
    "lbl.log_mode",
    "log_mode.ascii",
    "log_mode.hex",
    "log_mode.mixed",
    "chk.log_pause",
    "btn.log_clear",
    "btn.log_export",
    "col.log_time",
    "col.log_dir",
    "col.log_payload",

    "badge.live",
    "badge.paused",
    "plot.waiting_hint",
    "plot.sample_fmt",

    "status.idle",
    "status.connected_fmt",
    "status.disconnected",
    "status.connect_failed_fmt",
    "status.reconnect_failed_fmt",
    "status.applied_format_fmt",
    "status.format_updated",
    "status.invalid_settings_fmt",
    "status.tx_error_fmt",
    "status.csv_stopped",
    "status.csv_error_fmt",
    "status.log_export_failed",
    "status.log_exported_fmt",
    "status.frames_fmt",
    "status.csv_off",
    "status.csv_drop_fmt",
    "status.paused_tag",

    "dlg.save_csv_title",
    "dlg.save_csv_filter",
    "dlg.export_log_title",
    "dlg.export_log_filter",
    "msg.invalid_settings_fmt",
    "msg.connect_failed_fmt",
    "msg.csv_start_failed_fmt",
    "msg.csv_write_failed_fmt",
    "msg.log_open_failed_fmt",
    "msg.log_write_failed_fmt",
    "err.serial_port_empty",
    "err.invalid_baud_fmt",
    "err.tcp_host_empty",
    "err.invalid_tcp_port_fmt",
    "err.invalid_udp_port_fmt",
    "err.not_connected",
    "err.transport_open_fallback",
    "err.transport_reopen_fallback",
}};

struct BuiltInTable {
    const char *code;
    const char *nativeName;
    std::array<const char *, kStrIdCount> entries;
};

constexpr BuiltInTable kBuiltInEn = {
    "en", "English",
    {{
        "lazplot - Cross-Platform Real-Time Oscilloscope & Protocol Analyzer",
        "Source:",
        "Demo",
        "Serial",
        "TCP Client",
        "UDP",
        "Port / Host:",
        "Built-in Demo Generator",
        "0.0.0.0 (Listen)",
        "Refresh",
        "Baud / Port:",
        "Connect",
        "Disconnect",

        "Pause",
        "Resume",
        "Window:",
        "Auto Y",
        "YMin:",
        "YMax:",
        "Clear",
        "Record CSV",
        "Stop CSV",
        "Dark Mode",
        "Light Mode",

        "Source & Format",
        "Channels & Stats",
        "Quick Commands",
        "Packet Log",

        "Source Options",
        "Data Bits:",
        "Parity:",
        "None",
        "Odd",
        "Even",
        "Stop Bits:",
        "DTR",
        "RTS",
        "TCP Auto-Reconnect",
        "UDP Peer:",
        "Port:",
        "Demo Ch:",
        "Rate (Hz):",
        "Waveform:",
        "Sine",
        "Square",
        "Sawtooth",
        "Noisy PID Step",

        "Protocol & Parser",
        "Format:",
        "ASCII / CSV",
        "Simple Binary",
        "Framed Binary",
        "First Line Channel Names",
        "Data Type:",
        "Channels:",
        "Big-Endian",
        "Header (HEX):",
        "Length:",
        "Fixed",
        "uint8 Length",
        "uint16 LE Length",
        "Checksum:",
        "None",
        "Checksum Includes Length",
        "Apply Format",

        "Channel",
        "Visible",
        "Color",
        "Latest",
        "Min",
        "Max",
        "Mean",

        "Periodic Send:",
        "Slot:",
        "Slot {0}",
        "Interval (ms):",
        "None",
        "Send",

        "Filter:",
        "Mode:",
        "ASCII",
        "HEX",
        "Mixed",
        "Pause Follow",
        "Clear Log",
        "Export Log",
        "Time",
        "Dir",
        "Payload",

        "LIVE",
        "PAUSED",
        "Waiting for telemetry... Click Connect (Demo / Serial / TCP / UDP)",
        "Sample #{0}",

        "Idle",
        "Connected: {0}",
        "Disconnected",
        "Connect failed: {0}",
        "Reconnect failed: {0}",
        "Applied format: {0}",
        "Format settings updated",
        "Invalid settings: {0}",
        "TX error: {0}",
        "CSV recording stopped",
        "CSV error: {0}",
        "Log export write failed",
        "Exported {0} log rows",
        "Frames: {0} | Bad: {1} | ",
        "CSV: Off",
        " (drop {0})",
        " [PAUSED]",

        "Save Telemetry CSV",
        "CSV Files (*.csv)|*.csv|All Files (*.*)|*.*",
        "Export Packet Log",
        "Text Files (*.txt)|*.txt|Log Files (*.log)|*.log|All Files (*.*)|*.*",
        "Invalid connection settings:\n{0}",
        "Connection failed:\n{0}",
        "Failed to start CSV recording:\n{0}",
        "CSV recording stopped due to write error:\n{0}",
        "Failed to open log export file:\n{0}",
        "Failed while writing log export file:\n{0}",
        "Serial port is empty (select a port or click Refresh)",
        "Invalid baud rate '{0}' (expected integer 300..12000000)",
        "TCP host is empty",
        "Invalid TCP port '{0}' (expected integer 1..65535)",
        "Invalid UDP port '{0}' (expected integer 0..65535)",
        "Not connected",
        "Unable to open transport",
        "Unable to reopen transport",
    }}
};

constexpr BuiltInTable kBuiltInZhCn = {
    "zh-CN", "简体中文",
    {{
        "lazplot - 跨平台实时示波器与协议分析仪",
        "数据源:",
        "演示信号",
        "串口",
        "TCP 客户端",
        "UDP",
        "端口 / 主机:",
        "内置演示信号源",
        "0.0.0.0 (监听)",
        "刷新",
        "波特率/端口:",
        "连接",
        "断开连接",

        "暂停",
        "继续",
        "窗口:",
        "自动 Y",
        "YMin:",
        "YMax:",
        "清空",
        "录制 CSV",
        "停止录制",
        "暗黑模式",
        "亮色模式",

        "数据源与格式",
        "通道与统计",
        "快捷指令",
        "数据包日志",

        "数据源选项",
        "数据位:",
        "校验位:",
        "无",
        "奇校验",
        "偶校验",
        "停止位:",
        "DTR",
        "RTS",
        "TCP 自动重连",
        "UDP 目标:",
        "端口:",
        "演示通道:",
        "频率 (Hz):",
        "波形类型:",
        "正弦波",
        "方波",
        "锯齿波",
        "带噪 PID 阶跃",

        "协议与解析器",
        "格式:",
        "ASCII / CSV",
        "简单二进制",
        "帧同步二进制",
        "首行作为通道名称",
        "数据类型:",
        "通道数:",
        "大端字节序",
        "帧头 (HEX):",
        "长度:",
        "固定长度",
        "uint8 变长",
        "uint16 LE 变长",
        "校验方式:",
        "无",
        "校验包含长度字节",
        "应用格式",

        "通道",
        "显示",
        "颜色",
        "最新值",
        "最小值",
        "最大值",
        "均值",

        "定时发送:",
        "槽位:",
        "槽位 {0}",
        "周期 (ms):",
        "无",
        "发送",

        "过滤:",
        "模式:",
        "ASCII",
        "HEX",
        "混合",
        "暂停跟随",
        "清空日志",
        "导出日志",
        "时间",
        "方向",
        "数据内容",

        "LIVE",
        "PAUSED",
        "等待数据流... 点击“连接”开始采集 (演示 / 串口 / TCP / UDP)",
        "样本 #{0}",

        "空闲",
        "已连接: {0}",
        "已断开",
        "连接失败: {0}",
        "重连失败: {0}",
        "已应用格式: {0}",
        "格式设置已更新",
        "参数无效: {0}",
        "发送错误: {0}",
        "CSV 录制已停止",
        "CSV 错误: {0}",
        "日志导出写入失败",
        "已导出 {0} 条日志",
        "帧数: {0} | 坏帧: {1} | ",
        "CSV: 关",
        " (丢弃 {0})",
        " [已暂停]",

        "保存遥测 CSV",
        "CSV 文件 (*.csv)|*.csv|所有文件 (*.*)|*.*",
        "导出数据包日志",
        "文本文件 (*.txt)|*.txt|日志文件 (*.log)|*.log|所有文件 (*.*)|*.*",
        "连接参数无效:\n{0}",
        "连接失败:\n{0}",
        "启动 CSV 录制失败:\n{0}",
        "CSV 录制因写入错误而停止:\n{0}",
        "打开日志导出文件失败:\n{0}",
        "写入日志导出文件失败:\n{0}",
        "串口名为空（请选择串口或点击刷新）",
        "波特率无效 '{0}'（应为 300..12000000 的整数）",
        "TCP 主机地址为空",
        "TCP 端口无效 '{0}'（应为 1..65535 的整数）",
        "UDP 端口无效 '{0}'（应为 0..65535 的整数）",
        "尚未连接",
        "无法打开传输通道",
        "无法重新打开传输通道",
    }}
};

constexpr BuiltInTable kBuiltInZhTw = {
    "zh-TW", "繁體中文",
    {{
        "lazplot - 跨平台即時示波器與協定分析儀",
        "資料源:",
        "演示訊號",
        "序列埠",
        "TCP 用戶端",
        "UDP",
        "埠 / 主機:",
        "內建演示訊號源",
        "0.0.0.0 (監聽)",
        "重新整理",
        "鮑率 / 埠:",
        "連線",
        "中斷連線",

        "暫停",
        "繼續",
        "視窗:",
        "自動 Y",
        "YMin:",
        "YMax:",
        "清除",
        "錄製 CSV",
        "停止錄製",
        "深色模式",
        "淺色模式",

        "資料源與格式",
        "通道與統計",
        "快捷指令",
        "封包日誌",

        "資料源選項",
        "資料位元:",
        "同位:",
        "無",
        "奇同位",
        "偶同位",
        "停止位元:",
        "DTR",
        "RTS",
        "TCP 自動重連",
        "UDP 目標:",
        "埠:",
        "演示通道:",
        "頻率 (Hz):",
        "波形類型:",
        "正弦波",
        "方波",
        "鋸齒波",
        "帶噪 PID 階躍",

        "協定與解析器",
        "格式:",
        "ASCII / CSV",
        "簡單二進位",
        "訊框二進位",
        "首列作為通道名稱",
        "資料型別:",
        "通道數:",
        "大端位元序",
        "訊框頭 (HEX):",
        "長度:",
        "固定長度",
        "uint8 變長",
        "uint16 LE 變長",
        "校驗方式:",
        "無",
        "校驗包含長度位元組",
        "套用格式",

        "通道",
        "顯示",
        "顏色",
        "最新值",
        "最小值",
        "最大值",
        "均值",

        "定時傳送:",
        "槽位:",
        "槽位 {0}",
        "週期 (ms):",
        "無",
        "傳送",

        "篩選:",
        "模式:",
        "ASCII",
        "HEX",
        "混合",
        "暫停捲動",
        "清除日誌",
        "匯出日誌",
        "時間",
        "方向",
        "資料內容",

        "LIVE",
        "PAUSED",
        "等待資料串流... 點擊「連線」開始擷取 (演示 / 序列埠 / TCP / UDP)",
        "樣本 #{0}",

        "閒置",
        "已連線: {0}",
        "已中斷",
        "連線失敗: {0}",
        "重連失敗: {0}",
        "已套用格式: {0}",
        "格式設定已更新",
        "參數無效: {0}",
        "傳送錯誤: {0}",
        "CSV 錄製已停止",
        "CSV 錯誤: {0}",
        "日誌匯出寫入失敗",
        "已匯出 {0} 筆日誌",
        "訊框: {0} | 壞訊框: {1} | ",
        "CSV: 關",
        " (遺失 {0})",
        " [已暫停]",

        "儲存遙測 CSV",
        "CSV 檔案 (*.csv)|*.csv|所有檔案 (*.*)|*.*",
        "匯出封包日誌",
        "文字檔 (*.txt)|*.txt|日誌檔 (*.log)|*.log|所有檔案 (*.*)|*.*",
        "連線參數無效:\n{0}",
        "連線失敗:\n{0}",
        "啟動 CSV 錄製失敗:\n{0}",
        "CSV 錄製因寫入錯誤而停止:\n{0}",
        "開啟日誌匯出檔案失敗:\n{0}",
        "寫入日誌匯出檔案失敗:\n{0}",
        "序列埠名稱為空（請選擇序列埠或點擊重新整理）",
        "鮑率無效 '{0}'（應為 300..12000000 的整數）",
        "TCP 主機位址為空",
        "TCP 埠無效 '{0}'（應為 1..65535 的整數）",
        "UDP 埠無效 '{0}'（應為 0..65535 的整數）",
        "尚未連線",
        "無法開啟傳輸通道",
        "無法重新開啟傳輸通道",
    }}
};

constexpr BuiltInTable kBuiltInJa = {
    "ja", "日本語",
    {{
        "lazplot - リアルタイムオシロスコープ & プロトコル解析",
        "入力源:",
        "デモ信号",
        "シリアル",
        "TCP クライアント",
        "UDP",
        "ポート/ホスト:",
        "内蔵デモジェネレータ",
        "0.0.0.0 (待受)",
        "更新",
        "ボー/ポート:",
        "接続",
        "切断",

        "一時停止",
        "再開",
        "表示数:",
        "自動 Y",
        "YMin:",
        "YMax:",
        "クリア",
        "CSV 記録",
        "CSV 停止",
        "ダーク",
        "ライト",

        "入力源と形式",
        "チャンネル統計",
        "クイック送信",
        "パケットログ",

        "入力源オプション",
        "データ長:",
        "パリティ:",
        "なし",
        "奇数",
        "偶数",
        "ストップ:",
        "DTR",
        "RTS",
        "TCP 自動再接続",
        "UDP 送信先:",
        "ポート:",
        "デモ Ch:",
        "速度 (Hz):",
        "波形:",
        "正弦波",
        "矩形波",
        "のこぎり波",
        "ノイズ付 PID 応答",

        "プロトコルとパーサ",
        "形式:",
        "ASCII / CSV",
        "単純バイナリ",
        "フレームバイナリ",
        "先頭行をチャンネル名に",
        "データ型:",
        "チャンネル:",
        "ビッグエンディアン",
        "ヘッダ (HEX):",
        "長さ:",
        "固定長",
        "uint8 可変長",
        "uint16 LE 可変長",
        "チェック:",
        "なし",
        "長さバイトを検証に含む",
        "形式を適用",

        "チャンネル",
        "表示",
        "色",
        "最新値",
        "最小",
        "最大",
        "平均",

        "定期送信:",
        "枠:",
        "枠 {0}",
        "間隔 (ms):",
        "なし",
        "送信",

        "フィルタ:",
        "表示:",
        "ASCII",
        "HEX",
        "混在",
        "追従停止",
        "ログ消去",
        "ログ出力",
        "時刻",
        "方向",
        "データ",

        "LIVE",
        "PAUSED",
        "データ待機中... 「接続」をクリックして開始 (デモ / シリアル / TCP / UDP)",
        "サンプル #{0}",

        "待機中",
        "接続済: {0}",
        "切断しました",
        "接続失敗: {0}",
        "再接続失敗: {0}",
        "形式適用: {0}",
        "形式設定を更新しました",
        "設定エラー: {0}",
        "送信エラー: {0}",
        "CSV 記録を停止しました",
        "CSV エラー: {0}",
        "ログ出力の書き込みに失敗",
        "{0} 行のログを出力しました",
        "フレーム: {0} | 不正: {1} | ",
        "CSV: オフ",
        " (欠落 {0})",
        " [一時停止]",

        "テレメトリ CSV を保存",
        "CSV ファイル (*.csv)|*.csv|すべてのファイル (*.*)|*.*",
        "パケットログを出力",
        "テキスト (*.txt)|*.txt|ログ (*.log)|*.log|すべてのファイル (*.*)|*.*",
        "接続設定が無効です:\n{0}",
        "接続に失敗しました:\n{0}",
        "CSV 記録を開始できません:\n{0}",
        "書き込みエラーのため CSV 記録を停止しました:\n{0}",
        "ログ出力ファイルを開けません:\n{0}",
        "ログ出力ファイルの書き込みに失敗しました:\n{0}",
        "シリアルポートが空です（選択または「更新」を押してください）",
        "無効なボーレート '{0}' (300..12000000 の整数)",
        "TCP ホストが空です",
        "無効な TCP ポート '{0}' (1..65535 の整数)",
        "無効な UDP ポート '{0}' (0..65535 の整数)",
        "未接続です",
        "トランスポートを開けません",
        "トランスポートを再開できません",
    }}
};

constexpr BuiltInTable kBuiltInKo = {
    "ko", "한국어",
    {{
        "lazplot - 실시간 오실로스코프 & 프로토콜 분석기",
        "소스:",
        "데모",
        "시리얼",
        "TCP 클라이언트",
        "UDP",
        "포트 / 호스트:",
        "내장 데모 신호 발생기",
        "0.0.0.0 (수신)",
        "새로고침",
        "보드 / 포트:",
        "연결",
        "연결 해제",

        "일시정지",
        "재개",
        "창:",
        "자동 Y",
        "YMin:",
        "YMax:",
        "지우기",
        "CSV 기록",
        "CSV 중지",
        "다크 모드",
        "라이트",

        "소스 및 형식",
        "채널 및 통계",
        "빠른 명령",
        "패킷 로그",

        "소스 옵션",
        "데이터비트:",
        "패리티:",
        "없음",
        "홀수",
        "짝수",
        "정지비트:",
        "DTR",
        "RTS",
        "TCP 자동 재연결",
        "UDP 대상:",
        "포트:",
        "데모 채널:",
        "속도 (Hz):",
        "파형:",
        "사인파",
        "구형파",
        "톱니파",
        "노이즈 PID 스텝",

        "프로토콜 및 파서",
        "형식:",
        "ASCII / CSV",
        "단순 바이너리",
        "프레임 바이너리",
        "첫 줄을 채널 이름으로",
        "자료형:",
        "채널 수:",
        "빅 엔디안",
        "헤더 (HEX):",
        "길이:",
        "고정 길이",
        "uint8 가변",
        "uint16 LE 가변",
        "체크섬:",
        "없음",
        "체크섬에 길이 포함",
        "형식 적용",

        "채널",
        "표시",
        "색상",
        "최신값",
        "최소",
        "최대",
        "평균",

        "주기 전송:",
        "슬롯:",
        "슬롯 {0}",
        "주기 (ms):",
        "없음",
        "전송",

        "필터:",
        "모드:",
        "ASCII",
        "HEX",
        "혼합",
        "스크롤 멈춤",
        "로그 지우기",
        "로그 내보내기",
        "시간",
        "방향",
        "페이로드",

        "LIVE",
        "PAUSED",
        "데이터 대기 중... '연결'을 클릭하세요 (데모 / 시리얼 / TCP / UDP)",
        "샘플 #{0}",

        "대기",
        "연결됨: {0}",
        "연결 해제됨",
        "연결 실패: {0}",
        "재연결 실패: {0}",
        "형식 적용됨: {0}",
        "형식 설정이 업데이트됨",
        "잘못된 설정: {0}",
        "송신 오류: {0}",
        "CSV 기록 중지됨",
        "CSV 오류: {0}",
        "로그 내보내기 쓰기 실패",
        "로그 {0}행 내보내기 완료",
        "프레임: {0} | 오류: {1} | ",
        "CSV: 끔",
        " (손실 {0})",
        " [일시정지]",

        "텔레메트리 CSV 저장",
        "CSV 파일 (*.csv)|*.csv|모든 파일 (*.*)|*.*",
        "패킷 로그 내보내기",
        "텍스트 파일 (*.txt)|*.txt|로그 파일 (*.log)|*.log|모든 파일 (*.*)|*.*",
        "연결 설정이 올바르지 않습니다:\n{0}",
        "연결 실패:\n{0}",
        "CSV 기록을 시작할 수 없습니다:\n{0}",
        "쓰기 오류로 CSV 기록이 중지되었습니다:\n{0}",
        "로그 내보내기 파일을 열 수 없습니다:\n{0}",
        "로그 내보내기 파일 쓰기에 실패했습니다:\n{0}",
        "시리얼 포트가 비어 있습니다 (포트를 선택하거나 새로고침 클릭)",
        "잘못된 보드레이트 '{0}' (300..12000000 정수)",
        "TCP 호스트가 비어 있습니다",
        "잘못된 TCP 포트 '{0}' (1..65535 정수)",
        "잘못된 UDP 포트 '{0}' (0..65535 정수)",
        "연결되지 않음",
        "전송 채널을 열 수 없습니다",
        "전송 채널을 다시 열 수 없습니다",
    }}
};

constexpr BuiltInTable kBuiltInDe = {
    "de", "Deutsch",
    {{
        "lazplot - Echtzeit-Oszilloskop & Protokollanalysator",
        "Quelle:",
        "Demo",
        "Seriell",
        "TCP-Client",
        "UDP",
        "Port / Host:",
        "Interner Demo-Generator",
        "0.0.0.0 (Lauschen)",
        "Aktualis.",
        "Baud / Port:",
        "Verbinden",
        "Trennen",

        "Pause",
        "Weiter",
        "Fenster:",
        "Auto Y",
        "YMin:",
        "YMax:",
        "Leeren",
        "CSV aufn.",
        "CSV stopp.",
        "Dunkel",
        "Hell",

        "Quelle & Format",
        "Kanäle & Stats",
        "Schnellbefehle",
        "Paketprotokoll",

        "Quelloptionen",
        "Datenbits:",
        "Parität:",
        "Keine",
        "Unger.",
        "Gerade",
        "Stoppbits:",
        "DTR",
        "RTS",
        "TCP Auto-Reconnect",
        "UDP-Ziel:",
        "Port:",
        "Demo-Kan.:",
        "Rate (Hz):",
        "Wellenform:",
        "Sinus",
        "Rechteck",
        "Sägezahn",
        "PID-Sprung (verrauscht)",

        "Protokoll & Parser",
        "Format:",
        "ASCII / CSV",
        "Einfach Binär",
        "Frame Binär",
        "1. Zeile: Kanalnamen",
        "Datentyp:",
        "Kanäle:",
        "Big-Endian",
        "Header (HEX):",
        "Länge:",
        "Fest",
        "uint8 Länge",
        "uint16 LE Länge",
        "Prüfsum.:",
        "Keine",
        "Prüfsumme inkl. Länge",
        "Format anwenden",

        "Kanal",
        "Sichtbar",
        "Farbe",
        "Aktuell",
        "Min",
        "Max",
        "Mittel",

        "Zykl. senden:",
        "Slot:",
        "Slot {0}",
        "Intervall (ms):",
        "Keine",
        "Send.",

        "Filter:",
        "Modus:",
        "ASCII",
        "HEX",
        "Gemischt",
        "Folgen paus.",
        "Log leeren",
        "Exportieren",
        "Zeit",
        "Richt.",
        "Nutzdaten",

        "LIVE",
        "PAUSED",
        "Warte auf Daten... Klicken Sie auf Verbinden (Demo / Seriell / TCP / UDP)",
        "Sample #{0}",

        "Bereit",
        "Verbunden: {0}",
        "Getrennt",
        "Verbindung fehlgeschlagen: {0}",
        "Neuverbindung fehlgeschlagen: {0}",
        "Format angewendet: {0}",
        "Formateinstellungen aktualisiert",
        "Ungültige Einstellung: {0}",
        "TX-Fehler: {0}",
        "CSV-Aufnahme gestoppt",
        "CSV-Fehler: {0}",
        "Log-Export fehlgeschlagen",
        "{0} Log-Zeilen exportiert",
        "Frames: {0} | Fehler: {1} | ",
        "CSV: Aus",
        " (verl. {0})",
        " [PAUSE]",

        "Telemetrie-CSV speichern",
        "CSV-Dateien (*.csv)|*.csv|Alle Dateien (*.*)|*.*",
        "Paketprotokoll exportieren",
        "Textdateien (*.txt)|*.txt|Logdateien (*.log)|*.log|Alle Dateien (*.*)|*.*",
        "Ungültige Verbindungseinstellungen:\n{0}",
        "Verbindung fehlgeschlagen:\n{0}",
        "CSV-Aufnahme konnte nicht gestartet werden:\n{0}",
        "CSV-Aufnahme wegen Schreibfehler gestoppt:\n{0}",
        "Log-Exportdatei konnte nicht geöffnet werden:\n{0}",
        "Fehler beim Schreiben der Log-Exportdatei:\n{0}",
        "Serieller Port ist leer (Port wählen oder Aktualisieren klicken)",
        "Ungültige Baudrate '{0}' (Ganzzahl 300..12000000 erwartet)",
        "TCP-Host ist leer",
        "Ungültiger TCP-Port '{0}' (Ganzzahl 1..65535 erwartet)",
        "Ungültiger UDP-Port '{0}' (Ganzzahl 0..65535 erwartet)",
        "Nicht verbunden",
        "Transport konnte nicht geöffnet werden",
        "Transport konnte nicht erneut geöffnet werden",
    }}
};

constexpr BuiltInTable kBuiltInFr = {
    "fr", "Français",
    {{
        "lazplot - Oscilloscope temps réel & Analyseur de protocole",
        "Source:",
        "Démo",
        "Série",
        "Client TCP",
        "UDP",
        "Port / Hôte:",
        "Générateur démo intégré",
        "0.0.0.0 (Écoute)",
        "Actual.",
        "Baud / Port:",
        "Connecter",
        "Déconnecter",

        "Pause",
        "Repr.",
        "Fenêtre:",
        "Y auto",
        "YMin:",
        "YMax:",
        "Effacer",
        "Enreg. CSV",
        "Arrêt CSV",
        "Sombre",
        "Clair",

        "Source & Format",
        "Canaux & Stats",
        "Commandes",
        "Journal paquets",

        "Options source",
        "Bits don.:",
        "Parité:",
        "Aucune",
        "Impaire",
        "Paire",
        "Bits stop:",
        "DTR",
        "RTS",
        "Reconnexion auto TCP",
        "Pair UDP:",
        "Port:",
        "Can. démo:",
        "Fréq (Hz):",
        "Forme:",
        "Sinus",
        "Carré",
        "Dents de scie",
        "Échelon PID bruité",

        "Protocole & Parseur",
        "Format:",
        "ASCII / CSV",
        "Binaire simple",
        "Binaire tramé",
        "1re ligne : noms canaux",
        "Type:",
        "Canaux:",
        "Big-Endian",
        "En-tête (HEX):",
        "Long.:",
        "Fixe",
        "Long. uint8",
        "Long. uint16 LE",
        "Somme:",
        "Aucune",
        "Somme inclut longueur",
        "Appliquer format",

        "Canal",
        "Visible",
        "Couleur",
        "Actuel",
        "Min",
        "Max",
        "Moy.",

        "Envoi périod.:",
        "Slot:",
        "Slot {0}",
        "Interv. (ms):",
        "Aucune",
        "Env.",

        "Filtre:",
        "Mode:",
        "ASCII",
        "HEX",
        "Mixte",
        "Figer suivi",
        "Vider log",
        "Exporter",
        "Heure",
        "Sens",
        "Données",

        "LIVE",
        "PAUSED",
        "En attente de données... Cliquez sur Connecter (Démo / Série / TCP / UDP)",
        "Échant. #{0}",

        "Inactif",
        "Connecté : {0}",
        "Déconnecté",
        "Échec connexion : {0}",
        "Échec reconnexion : {0}",
        "Format appliqué : {0}",
        "Paramètres de format mis à jour",
        "Paramètres invalides : {0}",
        "Erreur TX : {0}",
        "Enregistrement CSV arrêté",
        "Erreur CSV : {0}",
        "Échec d'écriture de l'export",
        "{0} lignes de journal exportées",
        "Trames : {0} | Erreurs : {1} | ",
        "CSV: Off",
        " (perte {0})",
        " [PAUSE]",

        "Enregistrer CSV télémétrie",
        "Fichiers CSV (*.csv)|*.csv|Tous les fichiers (*.*)|*.*",
        "Exporter le journal des paquets",
        "Fichiers texte (*.txt)|*.txt|Journaux (*.log)|*.log|Tous les fichiers (*.*)|*.*",
        "Paramètres de connexion invalides :\n{0}",
        "Échec de connexion :\n{0}",
        "Impossible de démarrer l'enregistrement CSV :\n{0}",
        "Enregistrement CSV arrêté suite à une erreur d'écriture :\n{0}",
        "Impossible d'ouvrir le fichier d'export :\n{0}",
        "Erreur lors de l'écriture du fichier d'export :\n{0}",
        "Le port série est vide (sélectionnez un port ou cliquez sur Actual.)",
        "Débit invalide '{0}' (entier 300..12000000 attendu)",
        "L'hôte TCP est vide",
        "Port TCP invalide '{0}' (entier 1..65535 attendu)",
        "Port UDP invalide '{0}' (entier 0..65535 attendu)",
        "Non connecté",
        "Impossible d'ouvrir le transport",
        "Impossible de rouvrir le transport",
    }}
};

constexpr BuiltInTable kBuiltInEs = {
    "es", "Español",
    {{
        "lazplot - Osciloscopio en tiempo real y Analizador de protocolos",
        "Fuente:",
        "Demo",
        "Serie",
        "Cliente TCP",
        "UDP",
        "Puerto/Host:",
        "Generador demo integrado",
        "0.0.0.0 (Escucha)",
        "Actualizar",
        "Baud/Puerto:",
        "Conectar",
        "Desconectar",

        "Pausa",
        "Seguir",
        "Ventana:",
        "Auto Y",
        "YMin:",
        "YMax:",
        "Limpiar",
        "Grabar CSV",
        "Parar CSV",
        "Oscuro",
        "Claro",

        "Fuente y formato",
        "Canales y estad.",
        "Comandos rápidos",
        "Registro",

        "Opciones de fuente",
        "Bits datos:",
        "Paridad:",
        "Ning.",
        "Impar",
        "Par",
        "Bits stop:",
        "DTR",
        "RTS",
        "Reconexión auto TCP",
        "Par UDP:",
        "Puerto:",
        "Can. demo:",
        "Tasa (Hz):",
        "Onda:",
        "Seno",
        "Cuadrada",
        "Diente sierra",
        "Escalón PID con ruido",

        "Protocolo y parser",
        "Formato:",
        "ASCII / CSV",
        "Binario simple",
        "Binario trama",
        "1.ª línea: nombres canal",
        "Tipo dato:",
        "Canales:",
        "Big-Endian",
        "Cabecera HEX:",
        "Long.:",
        "Fija",
        "Long. uint8",
        "Long. uint16 LE",
        "Checksum:",
        "Ning.",
        "Checksum incl. longitud",
        "Aplicar formato",

        "Canal",
        "Visible",
        "Color",
        "Último",
        "Mín",
        "Máx",
        "Media",

        "Envío periód.:",
        "Ran.:",
        "Ranura {0}",
        "Interv. (ms):",
        "Ning.",
        "Env.",

        "Filtro:",
        "Modo:",
        "ASCII",
        "HEX",
        "Mixto",
        "Pausar seg.",
        "Limpiar",
        "Exportar",
        "Hora",
        "Dir",
        "Datos",

        "LIVE",
        "PAUSED",
        "Esperando telemetría... Pulse Conectar (Demo / Serie / TCP / UDP)",
        "Muestra #{0}",

        "Inactivo",
        "Conectado: {0}",
        "Desconectado",
        "Error de conexión: {0}",
        "Error al reconectar: {0}",
        "Formato aplicado: {0}",
        "Ajustes de formato actualizados",
        "Ajustes inválidos: {0}",
        "Error TX: {0}",
        "Grabación CSV detenida",
        "Error CSV: {0}",
        "Error al escribir registro",
        "{0} filas de registro exportadas",
        "Tramas: {0} | Error: {1} | ",
        "CSV: Off",
        " (desc. {0})",
        " [PAUSA]",

        "Guardar CSV de telemetría",
        "Archivos CSV (*.csv)|*.csv|Todos los archivos (*.*)|*.*",
        "Exportar registro de paquetes",
        "Archivos texto (*.txt)|*.txt|Registros (*.log)|*.log|Todos (*.*)|*.*",
        "Ajustes de conexión no válidos:\n{0}",
        "Error de conexión:\n{0}",
        "No se pudo iniciar la grabación CSV:\n{0}",
        "Grabación CSV detenida por error de escritura:\n{0}",
        "No se pudo abrir el archivo de exportación:\n{0}",
        "Error al escribir el archivo de exportación:\n{0}",
        "El puerto serie está vacío (seleccione uno o pulse Actualizar)",
        "Velocidad inválida '{0}' (entero 300..12000000)",
        "El host TCP está vacío",
        "Puerto TCP inválido '{0}' (entero 1..65535)",
        "Puerto UDP inválido '{0}' (entero 0..65535)",
        "No conectado",
        "No se pudo abrir el transporte",
        "No se pudo reabrir el transporte",
    }}
};

constexpr BuiltInTable kBuiltInRu = {
    "ru", "Русский",
    {{
        "lazplot - Осциллограф реального времени и анализатор протоколов",
        "Источ.:",
        "Демо",
        "COM-порт",
        "TCP клиент",
        "UDP",
        "Порт / Хост:",
        "Встроенный демо-генератор",
        "0.0.0.0 (Приём)",
        "Обновить",
        "Бод / Порт:",
        "Подключить",
        "Отключить",

        "Пауза",
        "Продолж.",
        "Окно:",
        "Авто Y",
        "YMin:",
        "YMax:",
        "Очист.",
        "Запись CSV",
        "Стоп CSV",
        "Тёмная",
        "Светлая",

        "Ввод и формат",
        "Каналы и стат.",
        "Быстрые команды",
        "Журнал пакетов",

        "Параметры источника",
        "Биты дан.:",
        "Чётн.:",
        "Нет",
        "Нечёт",
        "Чёт",
        "Стоп-бит:",
        "DTR",
        "RTS",
        "Автопереподкл. TCP",
        "UDP узел:",
        "Порт:",
        "Демо кан.:",
        "Част. (Гц):",
        "Сигнал:",
        "Синус",
        "Меандр",
        "Пила",
        "PID с шумом",

        "Протокол и парсер",
        "Формат:",
        "ASCII / CSV",
        "Простой бинар.",
        "Кадровый бинар.",
        "1-я строка: имена каналов",
        "Тип дан.:",
        "Каналы:",
        "Big-Endian",
        "Загол. (HEX):",
        "Длина:",
        "Фикс.",
        "Длина uint8",
        "Длина uint16 LE",
        "Контр. с.:",
        "Нет",
        "CRC включает длину",
        "Применить",

        "Канал",
        "Видим",
        "Цвет",
        "Текущее",
        "Мин",
        "Макс",
        "Средн.",

        "Период. отпр.:",
        "Слот:",
        "Слот {0}",
        "Интерв. (мс):",
        "Нет",
        "Отпр.",

        "Фильтр:",
        "Режим:",
        "ASCII",
        "HEX",
        "Смеш.",
        "Пауза лога",
        "Очистить",
        "Экспорт",
        "Время",
        "Напр.",
        "Данные",

        "LIVE",
        "PAUSED",
        "Ожидание данных... Нажмите «Подключить» (Демо / COM / TCP / UDP)",
        "Отсчёт #{0}",

        "Ожидание",
        "Подключено: {0}",
        "Отключено",
        "Ошибка подключения: {0}",
        "Ошибка переподключения: {0}",
        "Формат применён: {0}",
        "Настройки формата обновлены",
        "Неверные настройки: {0}",
        "Ошибка TX: {0}",
        "Запись CSV остановлена",
        "Ошибка CSV: {0}",
        "Ошибка записи экспорта лога",
        "Экспортировано строк: {0}",
        "Кадры: {0} | Ошибки: {1} | ",
        "CSV: Выкл",
        " (потер. {0})",
        " [ПАУЗА]",

        "Сохранить CSV телеметрии",
        "Файлы CSV (*.csv)|*.csv|Все файлы (*.*)|*.*",
        "Экспорт журнала пакетов",
        "Текстовые (*.txt)|*.txt|Журналы (*.log)|*.log|Все файлы (*.*)|*.*",
        "Неверные параметры подключения:\n{0}",
        "Ошибка подключения:\n{0}",
        "Не удалось начать запись CSV:\n{0}",
        "Запись CSV остановлена из-за ошибки записи:\n{0}",
        "Не удалось открыть файл экспорта:\n{0}",
        "Ошибка при записи файла экспорта:\n{0}",
        "COM-порт не задан (выберите порт или нажмите Обновить)",
        "Неверная скорость '{0}' (целое 300..12000000)",
        "TCP-хост не задан",
        "Неверный TCP-порт '{0}' (целое 1..65535)",
        "Неверный UDP-порт '{0}' (целое 0..65535)",
        "Нет подключения",
        "Не удалось открыть транспорт",
        "Не удалось переоткрыть транспорт",
    }}
};

const BuiltInTable *const kAllBuiltIns[] = {
    &kBuiltInEn,
    &kBuiltInZhCn,
    &kBuiltInZhTw,
    &kBuiltInJa,
    &kBuiltInKo,
    &kBuiltInDe,
    &kBuiltInFr,
    &kBuiltInEs,
    &kBuiltInRu,
};

bool iequalsAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb)) return false;
    }
    return true;
}

std::string unescapeLangValue(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (size_t i = 0; i < sv.size(); ++i) {
        if (sv[i] == '\\' && i + 1 < sv.size()) {
            char next = sv[++i];
            if (next == 'n') out.push_back('\n');
            else if (next == 'r') out.push_back('\r');
            else if (next == 't') out.push_back('\t');
            else if (next == '\\') out.push_back('\\');
            else {
                out.push_back('\\');
                out.push_back(next);
            }
        } else {
            out.push_back(sv[i]);
        }
    }
    return out;
}

std::string escapeLangValue(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out.push_back(c);
    }
    return out;
}

std::string replacePlaceholder(const std::string &tmpl, std::string_view token, const std::string &value) {
    std::string out;
    out.reserve(tmpl.size() + value.size());
    size_t pos = 0;
    while (pos < tmpl.size()) {
        size_t hit = tmpl.find(token, pos);
        if (hit == std::string::npos) {
            out.append(tmpl, pos, std::string::npos);
            break;
        }
        out.append(tmpl, pos, hit - pos);
        out.append(value);
        pos = hit + token.size();
    }
    return out;
}

} // namespace

I18n::I18n() {
    packs_.reserve(sizeof(kAllBuiltIns) / sizeof(kAllBuiltIns[0]));
    for (const BuiltInTable *tbl : kAllBuiltIns) {
        Pack p;
        p.info.code = tbl->code;
        p.info.nativeName = tbl->nativeName;
        p.info.builtIn = true;
        for (size_t i = 0; i < kStrIdCount; ++i) {
            p.strings[i] = tbl->entries[i] ? tbl->entries[i] : "";
        }
        packs_.push_back(std::move(p));
    }
    rebuildInfoList();
    activeIndex_ = 0;
    activeCode_ = "en";
}

void I18n::rebuildInfoList() {
    languages_.clear();
    languages_.reserve(packs_.size());
    for (const auto &p : packs_) {
        languages_.push_back(p.info);
    }
}

int I18n::findPackIndexCaseInsensitive(std::string_view code) const noexcept {
    for (size_t i = 0; i < packs_.size(); ++i) {
        if (iequalsAscii(packs_[i].info.code, code)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

const char *I18n::keyOf(StrId id) noexcept {
    size_t idx = static_cast<size_t>(id);
    return (idx < kStrIdCount) ? kKeys[idx] : "";
}

bool I18n::parseKey(std::string_view key, StrId &out) noexcept {
    for (size_t i = 0; i < kStrIdCount; ++i) {
        if (key == kKeys[i]) {
            out = static_cast<StrId>(i);
            return true;
        }
    }
    return false;
}

bool I18n::hasOwnTranslation(size_t langIndex, StrId id) const noexcept {
    size_t idx = static_cast<size_t>(id);
    if (langIndex >= packs_.size() || idx >= kStrIdCount) return false;
    return !packs_[langIndex].strings[idx].empty();
}

std::string I18n::normalizeLocaleTag(std::string_view raw) {
    raw = floatfmt::trimAscii(raw);
    if (raw.empty()) return {};

    // Strip POSIX encoding/modifier suffixes (e.g. "zh_CN.UTF-8@euro" -> "zh_CN")
    size_t cut = raw.find_first_of(".@:;/\\");
    if (cut != std::string_view::npos) {
        raw = raw.substr(0, cut);
    }
    raw = floatfmt::trimAscii(raw);
    if (raw.empty() || iequalsAscii(raw, "C") || iequalsAscii(raw, "POSIX")) {
        return {};
    }

    std::string norm(raw);
    for (char &c : norm) {
        if (c == '_') c = '-';
    }
    return norm;
}

std::vector<std::string> I18n::detectSystemLocales() {
    std::vector<std::string> out;
    auto pushTag = [&](std::string_view raw) {
        std::string norm = normalizeLocaleTag(raw);
        if (!norm.empty()) {
            for (const auto &existing : out) {
                if (iequalsAscii(existing, norm)) return;
            }
            out.push_back(std::move(norm));
        }
    };
    auto pushColonList = [&](std::string_view list) {
        size_t pos = 0;
        while (pos <= list.size()) {
            size_t next = list.find(':', pos);
            std::string_view part = (next == std::string_view::npos)
                                        ? list.substr(pos)
                                        : list.substr(pos, next - pos);
            pushTag(part);
            if (next == std::string_view::npos) break;
            pos = next + 1;
        }
    };

#ifdef _WIN32
    // Prefer Windows Display UI language list (GetUserPreferredUILanguages), then regional locale fallback
    ULONG numLangs = 0;
    ULONG bufLen = 0;
    if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &numLangs, nullptr, &bufLen) && bufLen > 0) {
        std::vector<wchar_t> buf(bufLen, L'\0');
        if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &numLangs, buf.data(), &bufLen)) {
            const wchar_t *p = buf.data();
            const wchar_t *end = buf.data() + bufLen;
            while (p < end && *p != L'\0') {
                std::wstring ws(p);
                pushTag(pathutil::pathToUtf8(std::filesystem::path(ws)));
                p += ws.size() + 1;
            }
        }
    }
    wchar_t wloc[LOCALE_NAME_MAX_LENGTH] = {};
    if (GetUserDefaultLocaleName(wloc, LOCALE_NAME_MAX_LENGTH) > 0) {
        pushTag(pathutil::pathToUtf8(std::filesystem::path(wloc)));
    }
#elif defined(__APPLE__)
    CFArrayRef langs = CFLocaleCopyPreferredLanguages();
    if (langs) {
        CFIndex cnt = CFArrayGetCount(langs);
        for (CFIndex i = 0; i < cnt; ++i) {
            CFStringRef item = static_cast<CFStringRef>(CFArrayGetValueAtIndex(langs, i));
            char buf[128] = {};
            if (item && CFStringGetCString(item, buf, sizeof(buf), kCFStringEncodingUTF8)) {
                pushTag(buf);
            }
        }
        CFRelease(langs);
    }
#endif

    // POSIX locale precedence: LANGUAGE (colon list, unless LC_ALL/LANG is explicitly C/POSIX), then LC_ALL, LC_MESSAGES, LANG
    std::string lcAll = pathutil::getEnvUtf8("LC_ALL");
    std::string langEnv = pathutil::getEnvUtf8("LANG");
    std::string lcMsg = pathutil::getEnvUtf8("LC_MESSAGES");
    std::string languageEnv = pathutil::getEnvUtf8("LANGUAGE");
    bool explicitC = iequalsAscii(floatfmt::trimAscii(lcAll), "C") ||
                     iequalsAscii(floatfmt::trimAscii(lcAll), "POSIX") ||
                     (lcAll.empty() && (iequalsAscii(floatfmt::trimAscii(langEnv), "C") ||
                                        iequalsAscii(floatfmt::trimAscii(langEnv), "POSIX")));
    if (!explicitC && !languageEnv.empty()) {
        pushColonList(languageEnv);
    }
    pushTag(lcAll);
    pushTag(lcMsg);
    pushTag(langEnv);

    if (out.empty()) out.push_back("en");
    return out;
}

std::string I18n::detectSystemLocale() {
    auto list = detectSystemLocales();
    return list.empty() ? std::string("en") : list.front();
}

bool I18n::loadExternalFile(const std::string &fileUtf8) {
    namespace fs = std::filesystem;
    fs::path p = pathutil::utf8ToPath(fileUtf8);
    std::error_code ec;
    // Guard against huge/corrupt files in lang/ stalling startup
    constexpr uintmax_t kMaxLangFileBytes = 1024u * 1024u;
    uintmax_t fsz = fs::file_size(p, ec);
    if (ec || fsz == 0 || fsz > kMaxLangFileBytes) return false;

    std::ifstream ifs(p, std::ios::binary);
    if (!ifs.is_open()) return false;

    std::string stemCode = pathutil::pathToUtf8(p.stem());
    std::string metaCode;
    std::string metaName;
    std::vector<std::pair<StrId, std::string>> loaded;

    std::string line;
    bool firstLine = true;
    size_t lineCount = 0;
    while (lineCount < 8192u && std::getline(ifs, line)) {
        ++lineCount;
        // Strip UTF-8 BOM on first line if present
        if (firstLine) {
            firstLine = false;
            if (line.size() >= 3 &&
                static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB &&
                static_cast<unsigned char>(line[2]) == 0xBF) {
                line.erase(0, 3);
            }
        }
        std::string_view rawLine(line);
        while (!rawLine.empty() && (rawLine.back() == '\r' || rawLine.back() == '\n')) {
            rawLine.remove_suffix(1);
        }
        std::string_view trimmed = floatfmt::trimAscii(rawLine);
        if (trimmed.empty() || trimmed.front() == '#' || trimmed.front() == ';' || trimmed.front() == '[') {
            continue;
        }
        size_t eq = rawLine.find('=');
        if (eq == std::string_view::npos) continue;
        std::string_view key = floatfmt::trimAscii(rawLine.substr(0, eq));
        std::string val = unescapeLangValue(rawLine.substr(eq + 1));

        if (key == "_meta.code") {
            metaCode = std::string(floatfmt::trimAscii(val));
        } else if (key == "_meta.name") {
            metaName = std::string(floatfmt::trimAscii(val));
        } else {
            StrId id{};
            if (parseKey(key, id) && !val.empty()) {
                loaded.emplace_back(id, std::move(val));
            }
        }
    }

    // Normalize pack code consistently with resolveLanguageCode() and reject reserved/invalid tags
    std::string rawCode = metaCode.empty() ? stemCode : metaCode;
    std::string code = normalizeLocaleTag(rawCode);
    if (code.empty() || iequalsAscii(code, "auto") || loaded.empty()) return false;

    int existing = findPackIndexCaseInsensitive(code);
    if (existing >= 0) {
        Pack &dst = packs_[static_cast<size_t>(existing)];
        if (!metaName.empty()) {
            dst.info.nativeName = metaName;
        }
        for (const auto &kv : loaded) {
            dst.strings[static_cast<size_t>(kv.first)] = kv.second;
        }
    } else {
        Pack pack;
        pack.info.code = code;
        pack.info.nativeName = metaName.empty() ? code : metaName;
        pack.info.builtIn = false;
        // Start from English baseline so any untranslated key gracefully falls back to English
        pack.strings = packs_[0].strings;
        for (const auto &kv : loaded) {
            pack.strings[static_cast<size_t>(kv.first)] = kv.second;
        }
        packs_.push_back(std::move(pack));
    }
    rebuildInfoList();
    return true;
}

void I18n::loadExternalDirectory(const std::string &dirUtf8) {
    namespace fs = std::filesystem;
    if (dirUtf8.empty()) return;
    std::error_code ec;
    fs::path dir = pathutil::utf8ToPath(dirUtf8);
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return;

    std::vector<fs::path> files;
    fs::directory_iterator it(dir, ec);
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code fEc;
        if (!it->is_regular_file(fEc) || fEc) continue;
        std::string ext = pathutil::pathToUtf8(it->path().extension());
        if (iequalsAscii(ext, ".ini")) {
            files.push_back(it->path());
        }
    }
    std::sort(files.begin(), files.end());
    for (const auto &f : files) {
        (void)loadExternalFile(pathutil::pathToUtf8(f));
    }
}

std::string I18n::resolveLocaleList(std::string_view colonSeparated) const {
    auto matchSingle = [&](std::string_view rawToken) -> int {
        std::string target = normalizeLocaleTag(rawToken);
        if (target.empty()) return -1;

        // 1. Exact match (case-insensitive) FIRST so custom packs like zh-HK.ini / pt-BR.ini are reachable
        int idx = findPackIndexCaseInsensitive(target);
        if (idx >= 0) return idx;

        std::string lower = target;
        for (char &c : lower) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }

        // 2. Chinese script/region mapping (only for "zh" or "zh-*", never 3-letter codes like "zha")
        if (lower == "zh" || lower.rfind("zh-", 0) == 0) {
            const char *zhTarget =
                (lower.find("hant") != std::string::npos ||
                 lower.find("-tw") != std::string::npos ||
                 lower.find("-hk") != std::string::npos ||
                 lower.find("-mo") != std::string::npos)
                    ? "zh-TW"
                    : "zh-CN";
            idx = findPackIndexCaseInsensitive(zhTarget);
            if (idx >= 0) return idx;
        }

        // 3. Primary language subtag match (e.g. "de-AT" -> "de", "ja-JP" -> "ja", "fr-CA" -> "fr")
        size_t dash = target.find('-');
        std::string_view primary = (dash == std::string::npos)
                                       ? std::string_view(target)
                                       : std::string_view(target).substr(0, dash);
        idx = findPackIndexCaseInsensitive(primary);
        if (idx >= 0) return idx;

        for (size_t i = 0; i < packs_.size(); ++i) {
            size_t pd = packs_[i].info.code.find('-');
            if (pd != std::string::npos &&
                iequalsAscii(primary, std::string_view(packs_[i].info.code).substr(0, pd))) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };

    size_t pos = 0;
    while (pos <= colonSeparated.size()) {
        size_t next = colonSeparated.find(':', pos);
        std::string_view part = (next == std::string_view::npos)
                                    ? colonSeparated.substr(pos)
                                    : colonSeparated.substr(pos, next - pos);
        int idx = matchSingle(part);
        if (idx >= 0) {
            return packs_[static_cast<size_t>(idx)].info.code;
        }
        if (next == std::string_view::npos) break;
        pos = next + 1;
    }
    return "en";
}

std::string I18n::resolveLanguageCode(const std::string &requested) const {
    std::string trimmed = std::string(floatfmt::trimAscii(requested));
    if (trimmed.empty() || iequalsAscii(trimmed, "auto")) {
        auto locales = detectSystemLocales();
        std::string joined;
        for (size_t i = 0; i < locales.size(); ++i) {
            if (i > 0) joined.push_back(':');
            joined += locales[i];
        }
        return resolveLocaleList(joined);
    }
    return resolveLocaleList(trimmed);
}

std::string I18n::setLanguage(const std::string &codeOrAuto) {
    std::string resolved = resolveLanguageCode(codeOrAuto);
    int idx = findPackIndexCaseInsensitive(resolved);
    if (idx < 0) idx = 0;
    activeIndex_ = static_cast<size_t>(idx);
    activeCode_ = packs_[activeIndex_].info.code;
    return activeCode_;
}

const std::string &I18n::tr(StrId id) const noexcept {
    static const std::string kEmpty;
    size_t idx = static_cast<size_t>(id);
    if (idx >= kStrIdCount) return kEmpty;
    const std::string &v = packs_[activeIndex_].strings[idx];
    if (!v.empty()) return v;
    return packs_[0].strings[idx];
}

std::string I18n::format(StrId id, const std::string &arg0) const {
    return replacePlaceholder(tr(id), "{0}", arg0);
}

std::string I18n::format(StrId id, const std::string &arg0, const std::string &arg1) const {
    // Perform single-pass replacement so arg0 containing "{1}" is never re-expanded
    const std::string &tmpl = tr(id);
    std::string out;
    out.reserve(tmpl.size() + arg0.size() + arg1.size());
    for (size_t i = 0; i < tmpl.size();) {
        if (i + 2 < tmpl.size() && tmpl[i] == '{' && tmpl[i + 2] == '}') {
            if (tmpl[i + 1] == '0') {
                out.append(arg0);
                i += 3;
                continue;
            }
            if (tmpl[i + 1] == '1') {
                out.append(arg1);
                i += 3;
                continue;
            }
        }
        out.push_back(tmpl[i++]);
    }
    return out;
}

std::string I18n::dumpTemplateIni() {
    std::ostringstream oss;
    oss << "# lazplot external language pack template (UTF-8)\n"
        << "# Save as lang/<code>.ini beside the lazplot executable (e.g., lang/pt-BR.ini)\n"
        << "# Note: whitespace immediately after '=' is preserved verbatim (use key=value, not key = value)\n"
        << "# Built-in languages: en, zh-CN, zh-TW, ja, ko, de, fr, es, ru\n\n"
        << "[meta]\n"
        << "_meta.code=en\n"
        << "_meta.name=English\n\n"
        << "[strings]\n";
    for (size_t i = 0; i < kStrIdCount; ++i) {
        oss << kKeys[i] << "=" << escapeLangValue(kBuiltInEn.entries[i]) << "\n";
    }
    return oss.str();
}

} // namespace lazplot
