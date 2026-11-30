#include "MatchHistory.hpp"
#include "../Core/PathUtils.hpp"
#include <fstream>
#include <filesystem>
#ifdef _WIN32
#include <windows.h>
#endif
#include <sstream>
#include <algorithm>
#include <cstdio>

namespace MatchHistory {

namespace {

std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) { out.push_back(cur); cur.clear(); }
        else cur += c;
    }
    out.push_back(cur);
    return out;
}

std::string EncodeName(const std::string& name) {
    constexpr char digits[] = "0123456789ABCDEF";
    std::string result;
    for (unsigned char c : name) {
        result += digits[c >> 4];
        result += digits[c & 15];
    }
    return result;
}

bool DecodeName(const std::string& encoded, std::string& name) {
    if (encoded.size()%2) return false;
    auto nibble = [](char c) {
        if (c >= '0' && c <= '9') return c-'0';
        return c >= 'A' && c <= 'F' ? c-'A'+10 : -1;
    };
    for (size_t i=0; i<encoded.size(); i+=2) {
        const int a=nibble(encoded[i]), b=nibble(encoded[i+1]);
        if (a<0 || b<0) return false;
        name += static_cast<char>(a*16+b);
    }
    return true;
}

int ToInt(const std::string& s) {
    try { return std::stoi(s); } catch (...) { return 0; }
}

} // namespace

std::vector<MatchRecord> Load(const std::string& path) {
    std::vector<MatchRecord> out;
    // 用 PathUtils 读：Windows 下用户的安装/存档路径可能含中文
    std::string text;
    if (!PathUtils::ReadFileText(path, text)) return out;
    std::istringstream in(text);

    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        const auto f = Split(line, '|');
        if (f.size() < 10) continue;

        MatchRecord r;
        r.time        = f[0];
        r.modeId      = f[1];
        r.mapId       = f[2];
        r.scoreT      = ToInt(f[3]);
        r.scoreCT     = ToInt(f[4]);
        r.result      = f[5];
        r.kills       = ToInt(f[6]);
        r.deaths      = ToInt(f[7]);
        r.rounds      = ToInt(f[8]);
        r.durationSec = ToInt(f[9]);
        if (f.size() >= 16 && f[10]=="v2") {
            r.winner=ToInt(f[11]); r.playerTeam=ToInt(f[12]); r.abandoned=ToInt(f[13])!=0;
            r.takeoverKills=ToInt(f[14]); r.takeoverDeaths=ToInt(f[15]);
            for (size_t i=16; i<f.size(); ++i) {
                const auto values=Split(f[i],',');
                MatchHistoryRow p;
                if (values.size()!=7 || !DecodeName(values[0],p.name)) continue;
                p.team=ToInt(values[1]); p.kills=ToInt(values[2]); p.deaths=ToInt(values[3]);
                p.money=ToInt(values[4]); p.alive=ToInt(values[5])!=0; p.local=ToInt(values[6])!=0;
                r.players.push_back(std::move(p));
            }
        }
        out.push_back(std::move(r));
    }
    return out;
}

void Append(const std::string& path, const MatchRecord& rec) {
    // 读旧 + 追加 + 截断到上限后整体重写，保证文件不会无限增长
    auto all = Load(path);
    all.push_back(rec);
    if (static_cast<int>(all.size()) > kMaxRecords) {
        all.erase(all.begin(), all.begin() + (all.size() - kMaxRecords));
    }

    const auto dest = std::filesystem::u8path(path);
    auto temp = dest; temp += ".tmp";
    std::ostringstream out;
    out << "# CS2D 对局历史（time|mode|map|scoreT|scoreCT|result|kills|deaths|rounds|seconds）\n";
    for (const auto& r : all) {
        out << r.time << '|' << r.modeId << '|' << r.mapId << '|'
            << r.scoreT << '|' << r.scoreCT << '|' << r.result << '|'
            << r.kills << '|' << r.deaths << '|' << r.rounds << '|'
            << r.durationSec;
        if (!r.players.empty()) {
            out << "|v2|" << r.winner << '|' << r.playerTeam << '|' << r.abandoned
                << '|' << r.takeoverKills << '|' << r.takeoverDeaths;
            for (const auto& p : r.players)
                out << '|' << EncodeName(p.name) << ',' << p.team << ',' << p.kills << ','
                    << p.deaths << ',' << p.money << ',' << p.alive << ',' << p.local;
        }
        out << '\n';
    }
    const std::string bytes=out.str();
#ifdef _WIN32
    auto* file=_wfopen(temp.c_str(),L"wb");
#else
    auto* file=std::fopen(temp.c_str(),"wb");
#endif
    if (!file) return;
    const bool written=std::fwrite(bytes.data(),1,bytes.size(),file)==bytes.size();
    if (std::fclose(file)!=0 || !written) return;
#ifdef _WIN32
    MoveFileExW(temp.c_str(),dest.c_str(),MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
#else
    std::error_code ec;
    std::filesystem::rename(temp,dest,ec);
#endif
}

const char* ModeLabel(const std::string& modeId) {
    if (modeId == "bomb")    return "爆破";
    if (modeId == "elim")    return "团队歼灭";
    if (modeId == "dm")      return "死斗";
    return "未知";
}

const char* MapLabel(const std::string& mapId) {
    if (mapId == "ancient_ruins") return "古代遗迹";
    if (mapId == "dust_2")        return "沙漠2";
    if (mapId == "mirage")        return "荒漠迷城";
    return mapId.empty() ? "未知" : mapId.c_str();
}

const char* ResultLabel(const std::string& resultId) {
    if (resultId == "win")  return "胜利";
    if (resultId == "lose") return "失败";
    if (resultId == "draw") return "平局";
    return "未完成";
}

} // namespace MatchHistory
