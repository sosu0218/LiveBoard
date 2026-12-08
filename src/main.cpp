// LiveBoard — フェーズ1: データが取れるかだけ確かめる版 (画面には出さない)
//
// やることは1つだけ:
//   マルチの曲の間、ゲームの MultiplayerScoreProvider (順位表を持っている部品) の
//   Update() に相乗りして、全員の「順位・名前・スコア」を 1秒に1回、
//   standings.txt に書き出す。
//
// 画面に何も出さないので、もしデータが取れなくてもゲームは普通に遊べる。
// 取れたらフェーズ2で FloatingScreen に表示する。
//
// 確認済みの事実 (bs-cordl 4008 の実ヘッダーを 2026-12-06 に直接読んだ):
//   - GlobalNamespace::MultiplayerScoreProvider : MonoBehaviour
//   - get_rankedPlayers() -> IReadOnlyList_1<RankedPlayer*>* (順位順の全員リスト)
//   - RankedPlayer: get_score() / get_userName() / get_userId() /
//     get_isMe() / get_isConnected() / get_isFailed()
//   - get_scoresAvailable() -> bool
//   - Update() は毎フレーム呼ばれる (フックの相手はこれ)
//
// フックの書き方は beatsaber-hook 6.4.2 の MAKE_HOOK_MATCH / INSTALL_HOOK
// (sc2ad/beatsaber-hook の hooking.hpp を 2026-12-06 に直接読んで確認)。
// 取り付けは late_load() で行う (MultiplayerCore.Quest の main.cpp と同じ流れ:
//   il2cpp_functions::Init() -> フック取り付け)。
//
// まだ未確認で、初回クラウドビルドで確かめること:
//   - INSTALL_HOOK に渡すロガーの型 (ここでは自前の小さなロガーを使っている)
//   - rankedPlayers の get_Count() / get_Item(i) の呼び方
//   - ModData のパスが /sdcard/ModData/... で合っているか
//   ビルドのログを見て直す (HelloSos と同じやり方)。

#include "scotland2/shared/modloader.h"

#include <android/log.h>

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

#include "beatsaber-hook/shared/utils/hooking.hpp"
#include "beatsaber-hook/shared/utils/il2cpp-functions.hpp"
#include "GlobalNamespace/IConnectedPlayer.hpp"
#include "GlobalNamespace/IScoreSyncStateManager.hpp"
#include "GlobalNamespace/MultiplayerSyncState_3.hpp"
#include "GlobalNamespace/StateBuffer_3.hpp"
#include "GlobalNamespace/MultiplayerLocalActiveClient.hpp"
#include "GlobalNamespace/ScoreSyncStateManager.hpp"
#include "GlobalNamespace/RemoteMultiplayerSyncState_3.hpp"
#include "System/Collections/Generic/List_1.hpp"
#include "GlobalNamespace/StandardScoreSyncState.hpp"
#include "GlobalNamespace/MultiplayerScoreProvider.hpp"
#include "GlobalNamespace/MultiplayerSessionManager.hpp"
#include "GlobalNamespace/MultiplayerLeaderboardPanelController.hpp"
#include "GlobalNamespace/MultiplayerPositionHUDController.hpp"
#include "GlobalNamespace/MultiplayerPositionDisplay.hpp"
#include "GlobalNamespace/MultiplayerScoreRingManager.hpp"
#include "GlobalNamespace/ScoreController.hpp"
#include "System/Type.hpp"
#include "UnityEngine/GameObject.hpp"
#include "UnityEngine/Object.hpp"
#include "UnityEngine/Resources.hpp"

// LB_ID / LB_VERSION は CMakeLists.txt から渡される。
// (ID という名前は fmt のヘッダーと衝突するので使わない)
#ifndef LB_ID
#define LB_ID "liveboard"
#endif
#ifndef LB_VERSION
#define LB_VERSION "0.1.20"
#endif

namespace {

// ---------------------------------------------------------------------------
// ログ (Android の logcat に出す。paper2 は使わない)
// ---------------------------------------------------------------------------
void lbLog(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    __android_log_print(ANDROID_LOG_INFO, "LiveBoard", "%s", buf);
}

// INSTALL_HOOK に渡すだけの小さなロガー。
// beatsaber-hook の INSTALL_HOOK は info/debug/error/warning/critical を
// 呼べるものなら何でも受け付ける (hooking.hpp の is_logger を参照)。
struct LbLogger {
    void info(const char* fmt, ...) {
        char buf[512];
        va_list ap; va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
        __android_log_print(ANDROID_LOG_INFO, "LiveBoard", "%s", buf);
    }
    void debug(const char* fmt, ...) {
        char buf[512];
        va_list ap; va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
        __android_log_print(ANDROID_LOG_DEBUG, "LiveBoard", "%s", buf);
    }
    void error(const char* fmt, ...) {
        char buf[512];
        va_list ap; va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
        __android_log_print(ANDROID_LOG_ERROR, "LiveBoard", "%s", buf);
    }
    // beatsaber-hook の is_logger は warn という名前を要求する (warning ではダメ)。
    void warn(const char* fmt, ...) {
        char buf[512];
        va_list ap; va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
        __android_log_print(ANDROID_LOG_WARN, "LiveBoard", "%s", buf);
    }
    void critical(const char* fmt, ...) {
        char buf[512];
        va_list ap; va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
        __android_log_print(ANDROID_LOG_FATAL, "LiveBoard", "%s", buf);
    }
};
LbLogger lbLogger;

// ---------------------------------------------------------------------------
// 書き出し先
// ---------------------------------------------------------------------------
// ModData の決まりの場所 (Quest の mod はここに自分のファイルを置く)。
// フェーズ1の確認用。あとで実機で合っているか確かめる。
const char* kOutDir = "/sdcard/ModData/com.beatgames.beatsaber/Mods/liveboard";
const char* kOutFile = "/sdcard/ModData/com.beatgames.beatsaber/Mods/liveboard/standings.txt";
const char* kMarkerFile = "/sdcard/ModData/com.beatgames.beatsaber/Mods/liveboard/loaded.txt";

// 診断用の目印ファイルに1行書き足す。
// 実機テスト1回目で「フォルダはできるのに ofstream のファイルが残らない」
// という症状が出たので、C++ の stream はやめて POSIX の open/write で書く。
// 置き場所も2か所 (ModData と Download) にして、片方でも残れば切り分けられる。
// ModData への書き込みが失敗したら、理由 (errno) を Download 側に書き残す。
const char* kDownloadMarker = "/sdcard/Download/liveboard-loaded.txt";
const char* kDownloadStandings = "/sdcard/Download/liveboard-standings.txt";

int writeLineRaw(const char* path, const char* line) {
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd < 0) return errno;
    write(fd, line, strlen(line));
    write(fd, "\n", 1);
    close(fd);
    return 0;
}

// ダウンロード側の目印ファイルに1行足す。ドキュメント経由で読める実績のある場所。
void noteDownload(const char* line) {
    writeLineRaw(kDownloadMarker, line);
}

void appendMarker(const char* line) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(kOutDir, ec);
    int err = writeLineRaw(kMarkerFile, line);
    char buf[512];
    if (err != 0) {
        snprintf(buf, sizeof(buf), "%s (ModData failed errno=%d)", line, err);
    } else {
        snprintf(buf, sizeof(buf), "%s", line);
    }
    int derr = writeLineRaw(kDownloadMarker, buf);
    // ファイルが実機で見えない問題の切り分け用: 結果をフォルダ名でも残す。
    // フォルダはファイルアプリに確実に表示されるので、目印として使える。
    char sig[128];
    snprintf(sig, sizeof(sig), "sig_write_moddata_%s", err == 0 ? "ok" : "ng");
    fs::create_directories(std::string(kOutDir) + "/" + sig, ec);
    if (err != 0) {
        snprintf(sig, sizeof(sig), "sig_errno_%d", err);
        fs::create_directories(std::string(kOutDir) + "/" + sig, ec);
    }
    snprintf(sig, sizeof(sig), "sig_write_download_%s", derr == 0 ? "ok" : "ng");
    fs::create_directories(std::string(kOutDir) + "/" + sig, ec);
}

// 状態をフォルダ名で残す合図。ファイルが見えない環境でも、これで伝わる。
void signalFolder(const char* name) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(std::string(kOutDir) + "/" + name, ec);
}

void writeStandings(GlobalNamespace::MultiplayerScoreProvider* self, int writeCount) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(kOutDir, ec);

    // 中身はメモリ上で組み立ててから、最後に POSIX で一気に書く (ofstream は使わない)。
    // ModData と Download の両方に同じ内容を書く (Download はドキュメント経由で読める)。
    std::ostringstream out;
    auto flushToFile = [&]() {
        std::string text = out.str();
        int fd = open(kOutFile, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd < 0) {
            lbLog("standings.txt が開けなかった (書き込み %d 回目)", writeCount);
        } else {
            write(fd, text.data(), text.size());
            close(fd);
        }
        int fd2 = open(kDownloadStandings, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd2 >= 0) {
            write(fd2, text.data(), text.size());
            close(fd2);
        }
    };

    out << "LiveBoard standings (書き込み " << writeCount << " 回目)\n";
    out << "マルチの曲の途中の順位表だよ。1秒に1回書き換わる。\n";

    if (!self->get_scoresAvailable()) {
        out << "まだスコアが届いていない (scoresAvailable=false)\n";
        flushToFile();
        signalFolder("sig_scores_waiting");
        return;
    }

    auto ranked = self->get_rankedPlayers();
    if (!ranked) {
        out << "順位表がまだ無い (rankedPlayers=null)\n";
        flushToFile();
        return;
    }

    // bs-cordl のインターフェースは C++ の継承ではなく「変換」で使う決まり。
    // Count は IReadOnlyCollection 側の持ち物なので、変換メソッドで取りに行く。
    int count = ranked->i___System__Collections__Generic__IReadOnlyCollection_1_T_()->get_Count();
    out << "人数: " << count << "\n";
    {
        static int lastNotedCount = -1;
        if (count != lastNotedCount) {
            lastNotedCount = count;
            char note[128];
            snprintf(note, sizeof(note), "standings: %d 人の順位を書いたよ", count);
            noteDownload(note);
        }
    }
    {
        char sig[64];
        snprintf(sig, sizeof(sig), "sig_players_%d", count);
        signalFolder(sig);
    }
    for (int i = 0; i < count; i++) {
        auto player = ranked->get_Item(i);
        if (!player) {
            out << (i + 1) << ". (データなし)\n";
            continue;
        }
        std::string name = std::string(player->get_userName());
        int score = player->get_score();
        out << (i + 1) << ". " << name << " " << score;
        if (player->get_isMe()) out << " (あなた)";
        if (player->get_isFailed()) out << " (失敗)";
        if (!player->get_isConnected()) out << " (切断)";
        out << "\n";
    }
    flushToFile();
}

// 新しい通り道: スコア同期マネージャ (全員のスコアが集まる場所そのもの)。
// 見つけたものをここに保持して、カナリアの1秒処理から人数を数えてみる。
GlobalNamespace::IScoreSyncStateManager* g_syncMgr = nullptr;
GlobalNamespace::ScoreSyncStateManager* g_scoreSync = nullptr;
GlobalNamespace::MultiplayerSessionManager* g_session = nullptr;

// 探索の間隔 (0.1.18): ソロで遊んでいる間はマルチの部品が存在しないので、
// 5秒ごとの探索が永遠に続くと1フレーム落とす原因になりうる。見つからない
// 回数が12回 (約60秒) を超えたら30秒に1回まで落とす。マルチに入れば
// すぐ見つかるので、最初の60秒は5秒間隔のまま。古い相手を手放した時は
// また5秒間隔に戻す (下の writeStandingsFromSync の例外処理)。
std::chrono::seconds g_searchGap(5);

// 0.1.20: 同期マネージャ自身が持つ「つながっている人の状態リスト」の型。
using LbRemoteState = ::GlobalNamespace::RemoteMultiplayerSyncState_3<::GlobalNamespace::StandardScoreSyncState, ::GlobalNamespace::StandardScoreSyncState_Score, int32_t>;
using LbRemoteStateList = ::System::Collections::Generic::List_1<LbRemoteState*>;
using LbStateBuffer = ::GlobalNamespace::StateBuffer_3<::GlobalNamespace::StandardScoreSyncState, ::GlobalNamespace::StandardScoreSyncState_Score, int32_t>;
int g_searchMisses = 0;

void captureSyncManager(GlobalNamespace::IScoreSyncStateManager* mgr) {
    if (!mgr || g_syncMgr == mgr) return;
    g_syncMgr = mgr;
    signalFolder("sig_sync_captured");
    noteDownload("sync: スコア同期マネージャを確保したよ");
}

// 確保した同期マネージャで「接続プレイヤー数」が読めるか試す。
void trySyncCount() {
    if (!g_syncMgr) return;
    static bool noted = false;
    if (noted) return;
    try {
        auto* mgr5 = g_syncMgr->i___GlobalNamespace__IScoreSyncStateManager_5___GlobalNamespace__StandardScoreSyncState___GlobalNamespace__StandardScoreSyncState_Score_int32_t___GlobalNamespace__StandardScoreSyncStateNetSerializable____GlobalNamespace__StandardScoreSyncStateDeltaNetSerializable__();
        if (!mgr5) return;
        int count = mgr5->get_connectedPlayerCount();
        noted = true;
        signalFolder("sig_sync_ok");
        noteDownload("sync: 接続プレイヤー数が読めたよ");
        lbLog("sync connectedPlayerCount=%d", count);
    } catch (...) {
        noted = true;
        noteDownload("sync: 人数を数える時に例外が出た");
    }
}

// 同期マネージャ + セッション管理から全員のスコアを読んで、順位表を書く。
// カナリアの1秒処理から呼ばれる。これが新しい本命ルート。
void writeStandingsFromSync() {
    if (!g_scoreSync || !g_session) return;
    static int writeCount = 0;
    static int lastPlayerCount = -1;
    try {
        auto* players = g_session->get_connectedPlayers();
        if (!players) return;
        int count = players->i___System__Collections__Generic__IReadOnlyCollection_1_T_()->get_Count();
        // 0.1.19: 30秒ずっと0人なら、掴んでいる相手が古い (セッション終了済み等)
        // 可能性が高いので、手放して探し直す。
        static int zeroStreak = 0;
        if (count == 0) {
            if (++zeroStreak >= 30) {
                zeroStreak = 0;
                g_session = nullptr;
                g_scoreSync = nullptr;
                g_searchGap = std::chrono::seconds(5);
                g_searchMisses = 0;
                noteDownload("standings(sync): 0人が続いたので相手を探し直すよ");
                return;
            }
        } else {
            zeroStreak = 0;
        }
        struct Row {
            std::string name;
            int score;
            bool isMe;
            bool isConnected;
        };
        std::vector<Row> rows;
        for (int i = 0; i < count; i++) {
            auto* player = players->get_Item(i);
            if (!player) continue;
            Row row;
            row.name = std::string(player->get_userName());
            row.isMe = player->get_isMe();
            row.isConnected = player->get_isConnected();
            row.score = 0;
            auto* syncState = g_scoreSync->GetSyncStateForPlayer(player);
            if (syncState) {
                auto* buffer = syncState->get_stateBuffer();
                if (buffer) {
                    // GetLatestState は「その項目の最新値 (int)」を直接返す。
                    row.score = buffer->GetLatestState(::GlobalNamespace::StandardScoreSyncState_Score::ModifiedScore);
                }
            }
            rows.push_back(row);
        }
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.score > b.score; });
        writeCount++;
        std::ostringstream out;
        out << "LiveBoard standings (sync, 書き込み " << writeCount << " 回目)\n";
        out << "人数: " << rows.size() << "\n";
        for (std::size_t i = 0; i < rows.size(); i++) {
            out << (i + 1) << ". " << rows[i].name << " " << rows[i].score;
            if (rows[i].isMe) out << " (あなた)";
            if (!rows[i].isConnected) out << " (切断)";
            out << "\n";
        }
        std::string text = out.str();
        int fd = open(kOutFile, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd >= 0) {
            write(fd, text.data(), text.size());
            close(fd);
        }
        int fd2 = open(kDownloadStandings, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd2 >= 0) {
            write(fd2, text.data(), text.size());
            close(fd2);
        }
        if (static_cast<int>(rows.size()) != lastPlayerCount) {
            lastPlayerCount = static_cast<int>(rows.size());
            char sig[64];
            snprintf(sig, sizeof(sig), "sig_players_%d", lastPlayerCount);
            signalFolder(sig);
            char note[128];
            snprintf(note, sizeof(note), "standings(sync): %d 人の順位を書いたよ", lastPlayerCount);
            noteDownload(note);
        }
    } catch (...) {
        // 読み取りで例外が出たら、古い相手を掴んでいる可能性があるので手放す。
        // カナリア側がまた探し直す。探し直しは速い間隔 (5秒) から始める。
        g_session = nullptr;
        g_scoreSync = nullptr;
        g_searchGap = std::chrono::seconds(5);
        g_searchMisses = 0;
        static bool notedEx = false;
        if (!notedEx) {
            notedEx = true;
            noteDownload("standings(sync): 読む時に例外が出た");
        }
    }
}

// Update() が毎フレーム呼ばれるので、1秒に1回だけ書き出す。
void onProviderUpdate(GlobalNamespace::MultiplayerScoreProvider* self) {
    static bool firstSeen = false;
    static std::chrono::steady_clock::time_point lastWrite{};
    static int writeCount = 0;

    if (!firstSeen) {
        firstSeen = true;
        lbLog("MultiplayerScoreProvider を掴んだよ (マルチの曲が始まった)");
        signalFolder("sig_provider_seen");
        noteDownload("provider: マルチの曲で順位データを掴んだよ");
    }

    auto now = std::chrono::steady_clock::now();
    if (writeCount > 0 && now - lastWrite < std::chrono::seconds(1)) return;
    lastWrite = now;
    writeCount++;

    try {
        writeStandings(self, writeCount);
    } catch (...) {
        // 何か変なことが起きても、ゲームを巻き込まない。
        lbLog("順位表の書き出しで例外を無視した");
    }
}

} // namespace

// ---------------------------------------------------------------------------
// フック: MultiplayerScoreProvider::Update() に相乗りする
// ---------------------------------------------------------------------------
// この部品はマルチの曲の中でしか存在しない。だから Update() が呼ばれる
// こと自体が「今マルチの曲の中にいる」証拠になる。
MAKE_HOOK_MATCH(MultiplayerScoreProvider_Update,
                &GlobalNamespace::MultiplayerScoreProvider::Update,
                void, GlobalNamespace::MultiplayerScoreProvider* self) {
    // まず元の処理をそのまま動かす (ゲームの動きは変えない)。
    MultiplayerScoreProvider_Update(self);
    // そのあとで順位表を読み取る。
    onProviderUpdate(self);
}

// 予備の入口: 順位表示の部品が「その人の順位」を聞きに来るたびに呼ばれる。
// Update が呼ばれない環境でも、こちらが動けば同じデータに触れる。
MAKE_HOOK_MATCH(MultiplayerScoreProvider_GetPositionOfPlayer,
                &GlobalNamespace::MultiplayerScoreProvider::GetPositionOfPlayer,
                int32_t, GlobalNamespace::MultiplayerScoreProvider* self, StringW userId) {
    int32_t result = MultiplayerScoreProvider_GetPositionOfPlayer(self, userId);
    static bool firstPos = false;
    if (!firstPos) {
        firstPos = true;
        signalFolder("sig_getpos_seen");
    }
    onProviderUpdate(self);
    return result;
}

// オブジェクトの中のポインタ欄を、場所 (オフセット) で直接読む小さな道具。
// bs-cordl の def ファイルに欄の場所が書いてあるので、それを使う。
template <typename T>
T* readPtrField(void* obj, std::size_t offset) {
    if (!obj) return nullptr;
    return *reinterpret_cast<T**>(reinterpret_cast<char*>(obj) + offset);
}

// 本命1 (ロビー): ロビーの順位ボードの部品は、毎フレーム Update が呼ばれて、
// 中に順位データの入れ物 (_scoreProvider, 場所 0x28) を持っている。
// 入れ物本人は静かでも、こちらの Update 経由ならデータに触れる。
MAKE_HOOK_MATCH(MultiplayerLeaderboardPanelController_Update,
                &GlobalNamespace::MultiplayerLeaderboardPanelController::Update,
                void, GlobalNamespace::MultiplayerLeaderboardPanelController* self) {
    MultiplayerLeaderboardPanelController_Update(self);
    static bool firstPanel = false;
    auto* provider = readPtrField<GlobalNamespace::MultiplayerScoreProvider>(self, 0x28);
    if (provider) {
        if (!firstPanel) {
            firstPanel = true;
            signalFolder("sig_panel_seen");
            noteDownload("panel: ロビーのボード経由で入れ物を掴んだよ");
        }
        onProviderUpdate(provider);
    }
}

// 本命2 (曲の中): 曲中の順位表示 (何位か出す部品) も Update を持ち、
// 同じ入れ物 (_scoreProvider, 場所 0x40) を持っている。
MAKE_HOOK_MATCH(MultiplayerPositionHUDController_Update,
                &GlobalNamespace::MultiplayerPositionHUDController::Update,
                void, GlobalNamespace::MultiplayerPositionHUDController* self) {
    MultiplayerPositionHUDController_Update(self);
    static bool firstHud = false;
    auto* provider = readPtrField<GlobalNamespace::MultiplayerScoreProvider>(self, 0x40);
    if (provider) {
        if (!firstHud) {
            firstHud = true;
            signalFolder("sig_hud_seen");
            noteDownload("hud: 曲中の順位表示経由で入れ物を掴んだよ");
        }
        onProviderUpdate(provider);
    }
}

// 診断 (カナリア): ゲーム中ずっと呼ばれ続ける Unity の基本メソッド。
// これすら鳴らなければ、フックの仕組み自体がこの mod では働いていない。
// ついでに、ここは確実にメインスレッドで呼ばれるので、1秒に1回だけ
// 順位データの入れ物をシーン内から直接探す (誰かの Update 経由に頼らない)。
// 0.1.20: 名簿をセッション管理から読むのはやめて、同期マネージャ自身の
// 状態リスト (_connectedPlayerStates, 場所 0x30) から直接読む。
// get_connectedPlayerCount() が 0 を返していても、リスト側には人が
// 入っている可能性があるので、こちらを本命にする。
void writeStandingsFromStates() {
    if (!g_scoreSync) return;
    static int writeCount = 0;
    static int lastPlayerCount = -1;
    try {
        struct Row {
            std::string name;
            int score;
            bool isMe;
            bool isConnected;
        };
        std::vector<Row> rows;
        auto* states = readPtrField<LbRemoteStateList>(g_scoreSync, 0x30);
        if (states) {
            int count = states->get_Count();
            for (int i = 0; i < count; i++) {
                auto* state = states->get_Item(i);
                if (!state) continue;
                Row row;
                row.name = "?";
                row.score = 0;
                row.isMe = false;
                row.isConnected = true;
                auto* player = state->get_player();
                if (player) {
                    row.name = std::string(player->get_userName());
                    row.isMe = player->get_isMe();
                    row.isConnected = player->get_isConnected();
                }
                auto* buffer = state->get_stateBuffer();
                if (buffer) {
                    row.score = buffer->GetLatestState(::GlobalNamespace::StandardScoreSyncState_Score::ModifiedScore);
                }
                rows.push_back(row);
            }
        }
        // 自分の分はリストに入っていないことがあるので、localState から足す。
        bool hasMe = false;
        for (auto& r : rows) if (r.isMe) hasMe = true;
        if (!hasMe) {
            try {
                std::string localName = "あなた";
                if (g_session) {
                    auto* lp = readPtrField<GlobalNamespace::IConnectedPlayer>(g_session, 0x50);
                    if (lp) {
                        std::string n = std::string(lp->get_userName());
                        if (!n.empty()) localName = n;
                    }
                }
                auto* local = g_scoreSync->get_localState();
                if (local) {
                    // get_stateBuffer() はこの型ではリンクできないので、
                    // フィールド (場所 0x18) を直接読む。
                    auto* buffer = readPtrField<LbStateBuffer>(local, 0x18);
                    if (buffer) {
                        Row row;
                        row.name = localName;
                        row.score = buffer->GetLatestState(::GlobalNamespace::StandardScoreSyncState_Score::ModifiedScore);
                        row.isMe = true;
                        row.isConnected = true;
                        rows.push_back(row);
                    }
                }
            } catch (...) {
            }
        }
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.score > b.score; });
        writeCount++;
        std::ostringstream out;
        out << "LiveBoard standings (states, 書き込み " << writeCount << " 回目)\n";
        out << "人数: " << rows.size() << "\n";
        for (std::size_t i = 0; i < rows.size(); i++) {
            out << (i + 1) << ". " << rows[i].name << " " << rows[i].score;
            if (rows[i].isMe) out << " (あなた)";
            if (!rows[i].isConnected) out << " (切断)";
            out << "\n";
        }
        std::string text = out.str();
        int fd = open(kOutFile, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd >= 0) {
            write(fd, text.data(), text.size());
            close(fd);
        }
        int fd2 = open(kDownloadStandings, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd2 >= 0) {
            write(fd2, text.data(), text.size());
            close(fd2);
        }
        if (static_cast<int>(rows.size()) != lastPlayerCount) {
            lastPlayerCount = static_cast<int>(rows.size());
            char sig[64];
            snprintf(sig, sizeof(sig), "sig_players_%d", lastPlayerCount);
            signalFolder(sig);
            char note[128];
            snprintf(note, sizeof(note), "standings(states): %d 人の順位を書いたよ", lastPlayerCount);
            noteDownload(note);
        }
        // 0人が30回 (約30秒) 続いたら、掴んでいる相手が古い可能性があるので
        // 手放して探し直す。ただしリストが空でも自分の分だけは書けることが
        // あるので、「自分の分も含めて0人」の時だけ数える。
        static int zeroStreak = 0;
        if (rows.empty()) {
            if (++zeroStreak >= 30) {
                zeroStreak = 0;
                g_session = nullptr;
                g_scoreSync = nullptr;
                g_searchGap = std::chrono::seconds(5);
                g_searchMisses = 0;
                noteDownload("standings(states): 0人が続いたので相手を探し直すよ");
            }
        } else {
            zeroStreak = 0;
        }
    } catch (...) {
        g_session = nullptr;
        g_scoreSync = nullptr;
        g_searchGap = std::chrono::seconds(5);
        g_searchMisses = 0;
        static bool notedEx = false;
        if (!notedEx) {
            notedEx = true;
            noteDownload("standings(states): 読む時に例外が出た");
        }
    }
}

// 0.1.19: 候補が複数いる場合に「生きてる方」を見分けるための人数読み取り。
// 読めなかったら -1。
int rosterCountOf(GlobalNamespace::MultiplayerSessionManager* session) {
    if (!session) return -1;
    try {
        auto* players = session->get_connectedPlayers();
        if (!players) return -1;
        return players->i___System__Collections__Generic__IReadOnlyCollection_1_T_()->get_Count();
    } catch (...) {
        return -1;
    }
}

int statesCountOf(GlobalNamespace::ScoreSyncStateManager* mgr) {
    if (!mgr) return -1;
    try {
        auto* states = readPtrField<LbRemoteStateList>(mgr, 0x30);
        if (!states) return -1;
        return states->get_Count();
    } catch (...) {
        return -1;
    }
}

int syncCountOf(GlobalNamespace::ScoreSyncStateManager* mgr) {
    if (!mgr) return -1;
    try {
        return mgr->get_connectedPlayerCount();
    } catch (...) {
        return -1;
    }
}

MAKE_HOOK_MATCH(GameObject_SetActive,
                &UnityEngine::GameObject::SetActive,
                void, UnityEngine::GameObject* self, bool value) {
    GameObject_SetActive(self, value);
    static bool firstCanary = false;
    if (!firstCanary) {
        firstCanary = true;
        signalFolder("sig_canary_ok");
        noteDownload("canary: フックの仕組みは生きてるよ");
    }
    // 軽量化 (0.1.17): シーン内を全部探す処理は重いので、絞る。
    // 探すのは必要な2つ (セッション管理と同期マネージャ) だけ、見つかるまで5秒に1回だけ。
    // 両方見つかったら探すのを完全にやめて、1秒に1回の読み取りだけにする。
    // 軽量化 (0.1.18): ソロでは2つとも永遠に見つからないので、60秒たったら
    // 30秒に1回まで落とす。マルチに入れば最初の60秒で見つかるので問題ない。
    static auto lastSearch = std::chrono::steady_clock::now() - std::chrono::seconds(5);
    static auto lastWrite = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    if ((!g_session || !g_scoreSync) && now - lastSearch >= g_searchGap) {
        lastSearch = now;
        try {
            // 0.1.19: 候補は複数いることがある (メニュー用の眠った個体など)。
            // 全部の候補の人数を数えて、名簿が空でない「生きてる」個体だけを掴む。
            if (!g_session) {
                static ::System::Type* sessionTypeObj = nullptr;
                if (!sessionTypeObj) {
                    auto* klass = classof(GlobalNamespace::MultiplayerSessionManager*);
                    const Il2CppType* t = il2cpp_functions::class_get_type(klass);
                    sessionTypeObj = reinterpret_cast<::System::Type*>(il2cpp_functions::type_get_object(t));
                }
                auto allSessions = UnityEngine::Object::FindObjectsOfType(sessionTypeObj, true);
                int n = allSessions ? static_cast<int>(allSessions.size()) : 0;
                int best = 0;
                GlobalNamespace::MultiplayerSessionManager* bestSession = nullptr;
                GlobalNamespace::MultiplayerSessionManager* firstSession = nullptr;
                std::string counts;
                for (int i = 0; i < n; i++) {
                    auto* cand = reinterpret_cast<GlobalNamespace::MultiplayerSessionManager*>(allSessions[i].ptr());
                    if (!firstSession) firstSession = cand;
                    int c = rosterCountOf(cand);
                    if (!counts.empty()) counts += ",";
                    counts += std::to_string(c);
                    if (c > best) {
                        best = c;
                        bestSession = cand;
                    }
                }
                static std::string lastSig;
                std::string sig = "sessions:" + std::to_string(n) + "[" + counts + "]";
                if (sig != lastSig) {
                    lastSig = sig;
                    signalFolder("sig_session_found");
                    noteDownload(("session候補: " + sig).c_str());
                }
                // 0.1.20: 名簿が空でも、自分の名前を取るために最初の候補は掴む。
                if (bestSession) g_session = bestSession;
                else if (firstSession) g_session = firstSession;
            }
            if (!g_scoreSync) {
                static ::System::Type* syncTypeObj = nullptr;
                if (!syncTypeObj) {
                    auto* klass = classof(GlobalNamespace::ScoreSyncStateManager*);
                    const Il2CppType* t = il2cpp_functions::class_get_type(klass);
                    syncTypeObj = reinterpret_cast<::System::Type*>(il2cpp_functions::type_get_object(t));
                }
                auto allSyncs = UnityEngine::Object::FindObjectsOfType(syncTypeObj, true);
                int n = allSyncs ? static_cast<int>(allSyncs.size()) : 0;
                int best = 0;
                GlobalNamespace::ScoreSyncStateManager* bestSync = nullptr;
                GlobalNamespace::ScoreSyncStateManager* firstSync = nullptr;
                std::string counts;
                for (int i = 0; i < n; i++) {
                    auto* cand = reinterpret_cast<GlobalNamespace::ScoreSyncStateManager*>(allSyncs[i].ptr());
                    if (!firstSync) firstSync = cand;
                    int c = syncCountOf(cand);
                    int st = statesCountOf(cand);
                    if (!counts.empty()) counts += ",";
                    counts += std::to_string(c) + "/" + std::to_string(st);
                    int score = (st > 0 ? st : c);
                    if (score > best) {
                        best = score;
                        bestSync = cand;
                    }
                }
                static std::string lastSig;
                std::string sig = "syncs:" + std::to_string(n) + "[" + counts + "]";
                if (sig != lastSig) {
                    lastSig = sig;
                    signalFolder("sig_syncmgr_found");
                    noteDownload(("syncmgr候補: " + sig).c_str());
                }
                // 0.1.20: 人数の申告が0でも、状態リスト側に人がいる可能性があるので
                // 最初の候補は掴む (読み取りは writeStandingsFromStates が行う)。
                if (bestSync) g_scoreSync = bestSync;
                else if (firstSync) g_scoreSync = firstSync;
                if (g_scoreSync) {
                    static bool countNoted = false;
                    if (!countNoted) {
                        countNoted = true;
                        signalFolder("sig_sync_ok");
                        noteDownload("syncmgr: 候補を掴んだよ");
                    }
                }
            }
        } catch (...) {
            static bool notedEx = false;
            if (!notedEx) {
                notedEx = true;
                noteDownload("search: 探索で例外が出た");
            }
        }
        // 両方掴めなかった回を数えて、12回 (約60秒) を超えたら間隔を30秒に広げる。
        if (!g_session || !g_scoreSync) {
            if (++g_searchMisses >= 12) {
                g_searchGap = std::chrono::seconds(30);
            }
        }
    }
    if (g_scoreSync && now - lastWrite >= std::chrono::seconds(1)) {
        lastWrite = now;
        writeStandingsFromStates();
    }
}

// 本命3 (曲の中): 曲中の順位表示まわりの部品は Start がシーン読み込み時に
// 1回だけ呼ばれる。Update が止められていても Start は呼ばれることが多い。
// どちらも入れ物 (_scoreProvider) を持っている。
MAKE_HOOK_MATCH(MultiplayerPositionDisplay_Start,
                &GlobalNamespace::MultiplayerPositionDisplay::Start,
                void, GlobalNamespace::MultiplayerPositionDisplay* self) {
    MultiplayerPositionDisplay_Start(self);
    static bool firstDisplay = false;
    auto* provider = readPtrField<GlobalNamespace::MultiplayerScoreProvider>(self, 0x68);
    if (provider) {
        if (!firstDisplay) {
            firstDisplay = true;
            signalFolder("sig_display_seen");
            noteDownload("display: 順位表示の Start 経由で入れ物を掴んだよ");
        }
        onProviderUpdate(provider);
    }
}

MAKE_HOOK_MATCH(MultiplayerScoreRingManager_Start,
                &GlobalNamespace::MultiplayerScoreRingManager::Start,
                void, GlobalNamespace::MultiplayerScoreRingManager* self) {
    MultiplayerScoreRingManager_Start(self);
    static bool firstRing = false;
    auto* provider = readPtrField<GlobalNamespace::MultiplayerScoreProvider>(self, 0x50);
    if (provider) {
        if (!firstRing) {
            firstRing = true;
            signalFolder("sig_ring_seen");
            noteDownload("ring: スコアリングの Start 経由で入れ物を掴んだよ");
        }
        onProviderUpdate(provider);
    }
}

// 本命4 (曲の中): 曲中の自分側クライアントは Start が呼ばれて、
// スコア同期マネージャ (_scoreSyncStateManager, 場所 0x30) を持っている。
MAKE_HOOK_MATCH(MultiplayerLocalActiveClient_Start,
                &GlobalNamespace::MultiplayerLocalActiveClient::Start,
                void, GlobalNamespace::MultiplayerLocalActiveClient* self) {
    MultiplayerLocalActiveClient_Start(self);
    static bool firstClientStart = false;
    if (!firstClientStart) {
        firstClientStart = true;
        signalFolder("sig_client_start");
        noteDownload("client: Start 経由でクライアントを掴んだよ");
    }
    auto* syncMgr = readPtrField<GlobalNamespace::IScoreSyncStateManager>(self, 0x30);
    if (syncMgr) captureSyncManager(syncMgr);
}

// 診断3: ゲーム本体側のクラスのメソッドにフックがかかるかどうかの試金石。
// ScoreController はソロでもマルチでも曲中に LateUpdate が回る。
MAKE_HOOK_MATCH(ScoreController_LateUpdate,
                &GlobalNamespace::ScoreController::LateUpdate,
                void, GlobalNamespace::ScoreController* self) {
    ScoreController_LateUpdate(self);
    static bool firstScore = false;
    if (!firstScore) {
        firstScore = true;
        signalFolder("sig_score_seen");
        noteDownload("score: ゲーム本体側のフックも生きてるよ");
    }
}

// ---------------------------------------------------------------------------
// scotland2 の入口 (HelloSos と同じ形)
// ---------------------------------------------------------------------------
extern "C" void setup(CModInfo* info) {
    info->id = LB_ID;
    info->version = LB_VERSION;
    info->version_long = 0;
    appendMarker("setup: ローダーが mod を認識したよ");
    signalFolder("sig_setup_ok");
    // 版ごとに名前が変わる隣のフォルダ。Mods の一覧でこれが見えたら、
    // この版のコードが本当に動いた動かぬ証拠になる。
    {
        std::error_code ec;
        std::filesystem::create_directories(
            "/sdcard/ModData/com.beatgames.beatsaber/Mods/liveboard_v0120_ran", ec);
    }
}

extern "C" void load() {
    lbLog("LiveBoard を読み込んだよ (フェーズ1: 順位表をファイルに書くだけ)");
    appendMarker("load: mod が読み込まれたよ");
    signalFolder("sig_load_ok");
}

extern "C" void late_load() {
    signalFolder("sig_late_load_ok");
    // il2cpp の関数を解決してからフックを取り付ける。
    il2cpp_functions::Init();
    // 取り付ける前に、対象のメソッドが見つかるかを自分で確かめて目印に残す。
    // (INSTALL_HOOK の失敗はログにしか出なくて、実機では読めないので)
    noteDownload(Hook_MultiplayerScoreProvider_Update::getInfo() ? "info update: found" : "info update: MISSING");
    noteDownload(Hook_MultiplayerScoreProvider_GetPositionOfPlayer::getInfo() ? "info getpos: found" : "info getpos: MISSING");
    noteDownload(Hook_GameObject_SetActive::getInfo() ? "info canary: found" : "info canary: MISSING");
    noteDownload(Hook_MultiplayerLeaderboardPanelController_Update::getInfo() ? "info panel: found" : "info panel: MISSING");
    noteDownload(Hook_MultiplayerPositionHUDController_Update::getInfo() ? "info hud: found" : "info hud: MISSING");
    noteDownload(Hook_ScoreController_LateUpdate::getInfo() ? "info score: found" : "info score: MISSING");
    noteDownload(Hook_MultiplayerPositionDisplay_Start::getInfo() ? "info display: found" : "info display: MISSING");
    noteDownload(Hook_MultiplayerScoreRingManager_Start::getInfo() ? "info ring: found" : "info ring: MISSING");
    noteDownload(Hook_MultiplayerLocalActiveClient_Start::getInfo() ? "info client: found" : "info client: MISSING");
    INSTALL_HOOK(lbLogger, MultiplayerLocalActiveClient_Start);
    INSTALL_HOOK(lbLogger, MultiplayerScoreProvider_Update);
    INSTALL_HOOK(lbLogger, MultiplayerScoreProvider_GetPositionOfPlayer);
    INSTALL_HOOK(lbLogger, GameObject_SetActive);
    INSTALL_HOOK(lbLogger, MultiplayerLeaderboardPanelController_Update);
    INSTALL_HOOK(lbLogger, MultiplayerPositionHUDController_Update);
    INSTALL_HOOK(lbLogger, ScoreController_LateUpdate);
    INSTALL_HOOK(lbLogger, MultiplayerPositionDisplay_Start);
    INSTALL_HOOK(lbLogger, MultiplayerScoreRingManager_Start);
    lbLog("LiveBoard のフックを取り付けたよ");
    appendMarker("late_load: フック設置まで進んだよ");
    signalFolder("sig_hook_ok");
}
