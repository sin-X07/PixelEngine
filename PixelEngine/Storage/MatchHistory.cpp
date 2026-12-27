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
    if (encoded.size() % 2 != 0 || encoded.size() > 512) return false;
    auto nibble = [](char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    name.reserve(encoded.size() / 2);
    for (size_t i = 0; i < encoded.size(); i += 2) {
        const int a = nibble(encoded[i]), b = nibble(encoded[i + 1]);
        if (a < 0 || b < 0) return false;
        name += static_cast<char>(a * 16 + b);
    }
    return true;
}

std::string SanitizeField(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '|' || c == '\r' || c == '\n') out += '_';
        else out += c;
    }
    return out;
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
        if (!line.empty() && line.back() == '\r') line.pop_back();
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
                auto& s = r.report;
                if (values.size()==7 && values[0]=="stats") {
                    s.assists=ToInt(values[1]); s.damage=ToInt(values[2]); s.headshots=ToInt(values[3]);
                    s.plants=ToInt(values[4]); s.defuses=ToInt(values[5]); s.clutches=ToInt(values[6]);
                    continue;
                }
                if (values.size()==5 && values[0]=="round") {
                    int n=ToInt(values[1]), reason=ToInt(values[2]);
                    if (n>0 && n<=32 && reason>=0 && reason<=int(Verdict::Draw) && s.timeline.size()<32)
                        s.timeline.push_back({n,Verdict(reason),ToInt(values[3])!=0,ToInt(values[4])!=0});
                    continue;
                }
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

    std::ostringstream out;
    out << "# CS2D 对局历史（time|mode|map|scoreT|scoreCT|result|kills|deaths|rounds|seconds）\n";
    for (const auto& r : all) {
        out << SanitizeField(r.time) << '|' << SanitizeField(r.modeId) << '|' << SanitizeField(r.mapId) << '|'
            << r.scoreT << '|' << r.scoreCT << '|' << SanitizeField(r.result) << '|'
            << r.kills << '|' << r.deaths << '|' << r.rounds << '|'
            << r.durationSec;
        if (!r.players.empty() || !r.report.timeline.empty()) {
            out << "|v2|" << r.winner << '|' << r.playerTeam << '|' << r.abandoned
                << '|' << r.takeoverKills << '|' << r.takeoverDeaths;
            const auto& s = r.report;
            if (!s.timeline.empty()) {
                out << "|stats," << s.assists << ',' << s.damage << ',' << s.headshots << ','
                    << s.plants << ',' << s.defuses << ',' << s.clutches;
                for (const auto& e : s.timeline)
                    out << "|round," << e.number << ',' << int(e.reason) << ',' << e.won << ',' << e.ct;
            }
            for (const auto& p : r.players)
                out << '|' << EncodeName(p.name) << ',' << p.team << ',' << p.kills << ','
                    << p.deaths << ',' << p.money << ',' << p.alive << ',' << p.local;
        }
        out << '\n';
    }
    const std::string bytes = out.str();
    (void)PathUtils::WriteFileBytesAtomic(path, bytes.data(), bytes.size());
}

bool PersonalBest::Update(const MatchRecord& r) {
    if (r.abandoned || (r.modeId != "bomb" && r.modeId != "bomb_short")) return false;
    int& best = r.modeId=="bomb_short" ? shortKills : longKills;
    const bool changed = best < r.kills || bestDamage < r.report.damage ||
        (!defuse && r.report.defuses>0) || (!clutch && r.report.clutches>0);
    best = std::max(best,r.kills);
    bestDamage = std::max(bestDamage,r.report.damage);
    defuse |= r.report.defuses>0;
    clutch |= r.report.clutches>0;
    return changed;
}

bool PersonalBest::UpdateDeathmatchStreak(int streak) {
    if (streak <= deathmatchStreak) return false;
    deathmatchStreak = streak;
    return true;
}

void PersonalBest::Save(const std::string& path) const {
    std::ostringstream out;
    out << "v2 " << shortKills << ' ' << longKills << ' ' << bestDamage << ' '
        << defuse << ' ' << clutch << ' ' << lineup << ' ' << deathmatchStreak << '\n';
    const auto bytes = out.str();
    PathUtils::WriteFileBytesAtomic(path,bytes.data(),bytes.size());
}

void PersonalBest::Load(const std::string& path) {
    *this = {};
    std::string bytes, version;
    if (!PathUtils::ReadFileText(path,bytes)) return;
    std::istringstream in(bytes);
    PersonalBest tmp;
    if (!(in >> version >> tmp.shortKills >> tmp.longKills >> tmp.bestDamage >>
        tmp.defuse >> tmp.clutch >> tmp.lineup)) return;
    if (version == "v2") {
        if (!(in >> tmp.deathmatchStreak)) return;
    } else if (version != "v1") return;
    if (std::min({tmp.shortKills,tmp.longKills,tmp.bestDamage,tmp.deathmatchStreak}) >= 0)
        *this = tmp;
}

const char* ModeLabel(const std::string& modeId) {
    if (modeId == "bomb_short") return "短时赛";
    if (modeId == "bomb")    return "爆破";
    if (modeId == "elim")    return "团队歼灭";
    if (modeId == "dm")      return "死斗";
    return "未知";
}

const char* MapLabel(const std::string& mapId) {
    if (mapId == "ancient_ruins") return "古代遗迹";
    if (mapId == "dust_2")        return "沙漠2";
    if (mapId == "mirage")        return "荒漠迷城";
    if (mapId == "inferno") return "炼狱小镇";
    if (mapId == "cache") return "死城之谜";
    if (mapId == "cobblestone") return "古堡激战";
    if (mapId == "reactor") return "裂变基地";
    if (mapId == "riverside") return "河滨高架";
    if (mapId == "freight") return "北环货场";
    return mapId.empty() ? "未知" : mapId.c_str();
}

const char* ResultLabel(const std::string& resultId) {
    if (resultId == "win")  return "胜利";
    if (resultId == "lose") return "失败";
    if (resultId == "draw") return "平局";
    return "未完成";
}

} // namespace MatchHistory
