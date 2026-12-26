#include "CS2DSimulation.hpp"
#include "Tuning.hpp"
#include "../CS2D/MiniJSON.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <iostream>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include "../Core/PathUtils.hpp"
#include <unordered_set>
#include <unordered_map>

// ============================================================================
// 教练层的 LLM 接入（结构化输出 + 短摘要 + TTL + 复盘笔记）
//
//   - system prompt 按地图固定（角色 / 输出契约 / 区域表 / _common + 地图手册）
//   - user 只放「会变的短摘要」，控制在几十 token
//   - 战术库按 playbookId 缓存；缺地图文件时只用 _common.txt
//   - 加载时用 world->GetAreas() 校验手册里的区域名，尽早暴露拼写错误
//   - response_format:json_schema 强制结构化输出，游戏侧再校验一次
//   - 每条计划带 ttl_s；回包时回合号或炸弹状态变了就丢弃
//   - 回合结束额外请求一次「一句话复盘」，滚动保留最近 5 条笔记
// ============================================================================

namespace {

// ---- 教练层可调项（环境变量覆盖，默认值即"新行为"）----
int CoachEnvInt(const char* name, int def) {
    const char* v = std::getenv(name);
    return (v && *v) ? std::atoi(v) : def;
}
bool CoachSlotsEqual(const TeamPlan& a, const TeamPlan& b) {
    for (size_t i = 0; i < a.slots.size(); ++i) {
        if (a.slots[i].area != b.slots[i].area) return false;
        if (a.slots[i].role != b.slots[i].role) return false;
    }
    return true;
}

bool CoachEnvFlag(const char* name, bool def) {
    const char* v = std::getenv(name);
    return (v && *v) ? (std::atoi(v) != 0) : def;
}
// 按"字符数"截断 UTF-8 字符串，避免切断多字节字符
std::string TruncateUtf8(const std::string& in, size_t maxChars) {
    size_t chars = 0;
    size_t i = 0;
    while (i < in.size() && chars < maxChars) {
        ++i;
        while (i < in.size() && (static_cast<unsigned char>(in[i]) & 0xC0) == 0x80) ++i;
        ++chars;
    }
    return in.substr(0, i);
}


const char* IntentLabel(PlanIntent i) {
    switch (i) {
        case PlanIntent::RushA:   return "rush_a";
        case PlanIntent::RushB:   return "rush_b";
        case PlanIntent::SplitA:  return "split_a";
        case PlanIntent::SplitB:  return "split_b";
        case PlanIntent::StackA:  return "stack_a";
        case PlanIntent::StackB:  return "stack_b";
        case PlanIntent::RetakeA: return "retake_a";
        case PlanIntent::RetakeB: return "retake_b";
        case PlanIntent::Save:    return "save";
    case PlanIntent::RotateA: return "rotate_a";
    case PlanIntent::RotateB: return "rotate_b";
        case PlanIntent::FakeThenOther: return "fake";
        default:                  return "default";
    }
}

bool ParseIntent(const std::string& v, PlanIntent& out) {
    if (v == "default")  { out = PlanIntent::Default; return true; }
    if (v == "rush_a")   { out = PlanIntent::RushA;   return true; }
    if (v == "rush_b")   { out = PlanIntent::RushB;   return true; }
    if (v == "split_a")  { out = PlanIntent::SplitA;  return true; }
    if (v == "split_b")  { out = PlanIntent::SplitB;  return true; }
    if (v == "stack_a")  { out = PlanIntent::StackA;  return true; }
    if (v == "stack_b")  { out = PlanIntent::StackB;  return true; }
    if (v == "retake_a") { out = PlanIntent::RetakeA; return true; }
    if (v == "retake_b") { out = PlanIntent::RetakeB; return true; }
    if (v == "save")     { out = PlanIntent::Save;    return true; }
    if (v == "rotate_a") { out = PlanIntent::RotateA; return true; }
    if (v == "rotate_b") { out = PlanIntent::RotateB; return true; }
    if (v == "fake")     { out = PlanIntent::FakeThenOther; return true; }
    return false;
}

bool ParseTempo(const std::string& v, Tempo& out) {
    if (v == "slow")   { out = Tempo::Slow;   return true; }
    if (v == "normal") { out = Tempo::Normal; return true; }
    if (v == "fast")   { out = Tempo::Fast;   return true; }
    return false;
}

bool ParseRole(const std::string& v, CoachRole& out) {
    if (v == "entry")   { out = CoachRole::Entry;   return true; }
    if (v == "support") { out = CoachRole::Support; return true; }
    if (v == "lurk")    { out = CoachRole::Lurk;    return true; }
    if (v == "anchor")  { out = CoachRole::Anchor;  return true; }
    if (v == "awper")   { out = CoachRole::Awper;   return true; }
    return false;
}

std::string Lower(const std::string& s) {
    std::string r = s;
    std::transform(r.begin(), r.end(), r.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return r;
}

struct CoachAllowSet {
    std::vector<std::string> intents;   // 小写标签，与 IntentLabel 一致
    std::vector<std::string> targets;   // "A","B","MID" 的子集（可含空串）
    std::vector<std::string> areas;     // 地图区域名
    std::string plantTarget;
    PlanIntent plantIntent = PlanIntent::Default;
    bool saveRequired = false;
};

bool ContainsCI(const std::vector<std::string>& v, const std::string& s) {
    const std::string t = Lower(s);
    for (const auto& x : v) {
        if (Lower(x) == t) return true;
    }
    return false;
}

std::string CoachBombSite(const CS2DWorld* world, float x, float y) {
    const auto* site = world ? world->FindBombSiteAt(x, y) : nullptr;
    return site && (site->name == "A" || site->name == "B") ? site->name : "";
}

// 根据阵营 / 炸弹 / 经济，算出「当前允许的战术闭集」
CoachAllowSet BuildAllowSet(Team team, const std::string& plantTarget, bool saveRequired, bool rotateAllowed,
                            const CS2DWorld* world) {
    CoachAllowSet a;
    if (!plantTarget.empty()) {
        const bool onB = plantTarget == "B";
        a.plantTarget = plantTarget;
        a.plantIntent = team == Team::CT ? (onB ? PlanIntent::RetakeB : PlanIntent::RetakeA)
                                        : (onB ? PlanIntent::StackB : PlanIntent::StackA);
        a.intents = {IntentLabel(a.plantIntent)};
        a.targets = {plantTarget};
        return a;
    }
    a.saveRequired = saveRequired;
    if (saveRequired) {
        a.intents = {"save"};
        a.targets = {""};
        return a;
    } else if (team == Team::CT) {
        a.intents = {"default", "stack_a", "stack_b"};
    } else {
        a.intents = {"default", "rush_a", "rush_b", "split_a", "split_b", "fake"};
        if (rotateAllowed) {
            a.intents.push_back("rotate_a");
            a.intents.push_back("rotate_b");
        }
    }

    a.targets = { "A", "B", "MID", "" };

    if (world) {
        for (const auto& ar : world->GetAreas()) a.areas.push_back(ar.name);
    }
    return a;
}

// 固定前缀：角色 + 词表 + 区域表 + 输出契约
// 按允许集合动态生成 json_schema 的 enum
std::string BuildCoachSchema(const CoachAllowSet& allow, bool compact = false) {
    if (!allow.plantTarget.empty()) {
        return R"({"type":"object","additionalProperties":false,"required":["tempo","ttl_s","reason"],"properties":{"tempo":{"enum":["slow","normal","fast"]},"ttl_s":{"type":"integer","minimum":3,"maximum":30},"reason":{"type":"string","maxLength":20}}})";
    }
    std::ostringstream o;
    o << "{\"type\":\"object\",\"additionalProperties\":false,"
         "\"required\":[\"intent\",\"target\",\"tempo\",\"ttl_s\",\"reason\"],"
         "\"properties\":{"
         "\"intent\":{\"enum\":[";
    for (size_t i = 0; i < allow.intents.size(); ++i) {
        if (i) o << ',';
        o << '"' << allow.intents[i] << '"';
    }
    o << "]},\"target\":{\"enum\":[";
    for (size_t i = 0; i < allow.targets.size(); ++i) {
        if (i) o << ',';
        o << '"' << allow.targets[i] << '"';
    }
    o << "]},"
         "\"tempo\":{\"enum\":[\"slow\",\"normal\",\"fast\"]},"
         "\"ttl_s\":{\"type\":\"integer\",\"minimum\":3,\"maximum\":30},"
         "\"reason\":{\"type\":\"string\",\"maxLength\":20}";
    if (!compact) {
        o << ",\"slots\":{\"type\":\"array\",\"maxItems\":5,"
             "\"items\":{\"type\":\"object\",\"additionalProperties\":false,"
             "\"required\":[\"slot\",\"role\"],"
             "\"properties\":{"
             "\"slot\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":4},"
             "\"role\":{\"enum\":[\"entry\",\"support\",\"lurk\",\"anchor\",\"awper\"]},"
             "\"area\":{\"type\":\"string\"}}}}";
    }
    o << "}}";
    return o.str();
}

// 0.5B 精简模式专用 System Prompt（与 tools/coach_train/prompt_spec.py 一字不差，不塞 11KB 手册）
std::string BuildCompactSystemPrompt(const std::string& mapId, bool postPlant, bool v2Style) {
    if (postPlant) {
        return "你是 PixelEngine CS2D 战术教练，地图:" + mapId +
               "。C4已下包，引擎已锁定包点与站位。"
               "严格只输出单个JSON对象：{\"tempo\":\"slow|normal|fast\",\"ttl_s\":3~30整数,\"reason\":\"20字内中文播报\"}。"
               "不要解释，不要代码块。";
    }
    if (v2Style) {
        return "你是 PixelEngine CS2D 战术教练，地图:" + mapId +
               "。只做战术决策，不写slots。"
               "严格遵循user首行「风格:稳健|激进|诡诈」的指挥性格，在允许列表中果断选择匹配战术（激进爱rush/split/重防，诡诈爱fake/split/反常赌点，稳健重运营）。"
               "严格只输出单个JSON对象："
               "{\"intent\":\"从允许列表选\",\"target\":\"A|B|MID|空\",\"tempo\":\"slow|normal|fast\","
               "\"ttl_s\":3~30整数,\"reason\":\"20字内带性格的中文队内播报\"}。"
               "不要解释，不要代码块。";
    }
    return "你是 PixelEngine CS2D 战术教练，地图:" + mapId +
           "。只做战术决策，不写slots。"
           "优先级:炸弹>经济>减员>情报>近局。"
           "严格只输出单个JSON对象："
           "{\"intent\":\"从允许列表选\",\"target\":\"A|B|MID|空\",\"tempo\":\"slow|normal|fast\","
           "\"ttl_s\":3~30整数,\"reason\":\"20字内中文队内播报\"}。"
           "不要解释，不要代码块。";
}

std::string NormalizeCoachStyle(const std::string& raw) {
    if (raw == "激进" || Lower(raw) == "aggressive") return "激进";
    if (raw == "诡诈" || Lower(raw) == "tricky")     return "诡诈";
    if (raw == "稳健" || Lower(raw) == "steady")     return "稳健";
    return "";
}


// 去掉 # 注释行，并按行截断到 kMaxBookBytes
std::string CleanPlaybookText(std::string raw) {
    constexpr size_t kMaxBookBytes = 12000;
    std::string cleaned;
    cleaned.reserve(raw.size());
    std::istringstream lines(raw);
    std::string line;
    while (std::getline(lines, line)) {
        std::string trimmed = line;
        while (!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t'))
            trimmed.erase(trimmed.begin());
        if (!trimmed.empty() && trimmed.front() == '#') continue;
        cleaned.append(line);
        cleaned.push_back('\n');
    }
    if (cleaned.size() > kMaxBookBytes) {
        size_t cut = cleaned.rfind('\n', kMaxBookBytes);
        if (cut == std::string::npos) cut = kMaxBookBytes;
        cleaned.resize(cut);
        std::cout << "[Coach] 战术库超过 " << kMaxBookBytes
                  << " 字节，已按行截断" << std::endl;
    }
    return cleaned;
}

std::string ReadPlaybookFile(const std::string& relPath) {
    const std::string path = PathUtils::ResolveAppPath(relPath);
    std::string text;
    if (!PathUtils::ReadFileText(path, text)) return {};
    std::string cleaned = CleanPlaybookText(text);
    if (!cleaned.empty()) {
        std::cout << "[Coach] 已加载战术库 (" << cleaned.size()
                  << " bytes): " << path << std::endl;
    }
    return cleaned;
}

std::string TrimText(const std::string& s) {
    const size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

// 解析地图文件头部的 [areas] 清单。
// 清单是「引擎区域名」的唯一权威声明，用于加载时校验；格式为空格/逗号分隔。
std::vector<std::string> ParseAreaManifest(const std::string& book) {
    std::vector<std::string> out;
    std::istringstream in(book);
    std::string line;
    bool inAreas = false;
    while (std::getline(in, line)) {
        const std::string t = TrimText(line);
        if (t.empty()) continue;
        if (t.front() == '[') {
            inAreas = (t == "[areas]" || t == "[area]");
            continue;
        }
        if (!inAreas) continue;
        if (t.front() == '#' || t.rfind("【", 0) == 0) { inAreas = false; continue; }

        std::string clean = t;
        const size_t hash = clean.find('#');
        if (hash != std::string::npos) clean.resize(hash);

        std::string cur;
        for (char ch : clean) {
            if (std::isspace(static_cast<unsigned char>(ch)) || ch == ',' || ch == ';') {
                if (!cur.empty()) { out.push_back(cur); cur.clear(); }
            } else {
                cur.push_back(ch);
            }
        }
        if (!cur.empty()) out.push_back(cur);
    }
    return out;
}

// [areas] 只用于加载校验；送进模型前去掉，避免和「可选区域」重复占 token。
std::string StripAreaManifest(const std::string& book) {
    std::istringstream in(book);
    std::ostringstream out;
    std::string line;
    bool inAreas = false;
    while (std::getline(in, line)) {
        const std::string t = TrimText(line);
        if (t == "[areas]" || t == "[area]") { inAreas = true; continue; }
        if (inAreas) {
            if (t.empty()) continue;
            if (t.front() != '[' && t.rfind("【", 0) != 0 && t.front() != '#') {
                continue;   // [areas] 段内的区域 token，不送模型
            }
            inAreas = false;   // 遇到下一个 section / 标题，继续正常输出
        }
        out << line << '\n';
    }
    return out.str();
}

// 收集手册里 "area":"X" / area="X" 两种写法引用的区域名（few-shot 与模板）。
void CollectAreaReferences(const std::string& book, const std::string& key,
                           char sep, std::vector<std::string>& out) {
    size_t pos = 0;
    while ((pos = book.find(key, pos)) != std::string::npos) {
        size_t p = pos + key.size();
        while (p < book.size() && std::isspace(static_cast<unsigned char>(book[p]))) ++p;
        if (p >= book.size() || book[p] != sep) { pos = p; continue; }
        ++p;
        while (p < book.size() && std::isspace(static_cast<unsigned char>(book[p]))) ++p;
        if (p >= book.size() || (book[p] != '"' && book[p] != '\'')) { pos = p; continue; }
        const char quote = book[p++];
        const size_t end = book.find(quote, p);
        if (end == std::string::npos) break;
        out.push_back(book.substr(p, end - p));
        pos = end + 1;
    }
}

// 收集正文里的 snake_case token（A_Site / B_Apts ...），用于抓模板/剧本中的拼写错误。
// 纯英文单词（Mid/Long/Site）不在此列，避免把社区别名/普通英文误报。
void CollectSnakeCaseTokens(const std::string& book, std::vector<std::string>& out) {
    std::string cur;
    auto flush = [&]() {
        if (cur.find('_') != std::string::npos) out.push_back(cur);
        cur.clear();
    };
    for (unsigned char c : book) {
        if (std::isalnum(c) || c == '_') {
            cur.push_back(static_cast<char>(c));
        } else {
            flush();
        }
    }
    flush();
}

// 加载时校验：手册声明的区域名 / slots 示例引用，必须存在于当前地图。
// 只警告不阻断；大小写不一致会给出正确写法，方便直接改手册。
void ValidatePlaybookAreasOnce(const std::string& mapId, const std::string& book,
                               const CS2DWorld* world) {
    if (!world || book.empty() || mapId.empty()) return;
    static std::unordered_set<std::string> validated;
    if (!validated.insert(mapId).second) return;

    std::unordered_set<std::string> exact;
    std::unordered_map<std::string, std::string> byLower;
    for (const auto& a : world->GetAreas()) {
        exact.insert(a.name);
        byLower.emplace(Lower(a.name), a.name);
    }

    // 卡片行里的 id/字段名不是区域名：先剔掉卡片元数据再校验
    std::string prose;
    {
        std::istringstream in(book);
        std::string line;
        while (std::getline(in, line)) {
            const std::string t = line.substr(line.find_first_not_of(" \t") == std::string::npos
                                                 ? line.size()
                                                 : line.find_first_not_of(" \t"));
            const bool meta = t.rfind("[card]", 0) == 0 || t.rfind("when:", 0) == 0 ||
                              t.rfind("intent:", 0) == 0 || t.rfind("target:", 0) == 0 ||
                              t.rfind("tempo:", 0) == 0 || t.rfind("ttl:", 0) == 0 ||
                              t.rfind("slots:", 0) == 0 || t.rfind("fallback:", 0) == 0 ||
                              (!t.empty() && std::isdigit(static_cast<unsigned char>(t[0])) &&
                               t.find(' ') != std::string::npos);
            if (!meta) prose += line + "\n";
        }
    }

    const std::vector<std::string> declared = ParseAreaManifest(book);
    std::vector<std::string> referenced;
    CollectAreaReferences(prose, "\"area\"", ':', referenced);
    CollectAreaReferences(prose, "area=", '=', referenced);
    std::vector<std::string> proseTokens;
    CollectSnakeCaseTokens(prose, proseTokens);

    if (declared.empty()) {
        std::cout << "[Coach] 警告: 战术库缺少 [areas] 区域清单，跳过区域名校验 ("
                  << mapId << ")" << std::endl;
    }

    std::unordered_set<std::string> reported;
    int unknown = 0;
    auto check = [&](const std::string& name, const char* source) {
        if (name.empty()) return;
        if (exact.find(name) != exact.end()) return;

        const auto lowerIt = byLower.find(Lower(name));
        if (lowerIt != byLower.end()) {
            if (reported.insert("case:" + Lower(name)).second) {
                std::cout << "[Coach] 警告: 战术库 " << source << " 区域 \""
                          << name << "\" 大小写不匹配，应为 \""
                          << lowerIt->second << "\" (" << mapId << ")" << std::endl;
            }
            return;
        }
        if (!reported.insert(name).second) return;
        ++unknown;
        std::cout << "[Coach] 警告: 战术库 " << source << " 区域 \"" << name
                  << "\" 不在 " << mapId << " 的区域表中" << std::endl;
    };

    for (const auto& n : declared) check(n, "[areas]");
    for (const auto& n : referenced) check(n, "slots.area");

    // 模板/剧本正文里的 snake_case token：跳过 intent/字段名，其余按区域名校验。
    static const std::unordered_set<std::string> kNonAreaTokens = {
        "ttl_s", "retake_", "retake_a", "retake_b",
        "rush_", "rush_a", "rush_b", "split_", "split_a", "split_b",
        "stack_", "stack_a", "stack_b", "rotate_", "rotate_a", "rotate_b",
        "force_buy", "half_buy", "full_buy", "eco_buy"
    };
    for (const auto& n : proseTokens) {
        if (kNonAreaTokens.find(n) == kNonAreaTokens.end()) check(n, "正文");
    }

    if (!declared.empty()) {
        std::cout << "[Coach] 战术库区域校验(" << mapId << "): 清单 "
                  << declared.size() << " 个, slots 示例 " << referenced.size()
                  << " 个, 未知 " << unknown << std::endl;
    }
}

bool IsSafePlaybookId(const std::string& id) {
    if (id.empty()) return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '-';
    });
}

// 战术库：按 playbookId 缓存，最终内容 = _common.txt + <playbookId>.txt。
// 路径 assets/config/coach/<playbookId>.txt；某图缺专属文件时只返回通用规则。
// 缓存只依赖文件内容，不依赖世界状态；一局内 system 前缀因此保持字节稳定。
const std::string& LoadCoachPlaybook(const std::string& playbookId) {
    static std::unordered_map<std::string, std::string> cache;
    static const std::string kEmpty;

    if (!IsSafePlaybookId(playbookId)) {
        if (!playbookId.empty()) {
            std::cout << "[Coach] 非法战术库 id，忽略: " << playbookId << std::endl;
        }
        return kEmpty;
    }

    auto it = cache.find(playbookId);
    if (it != cache.end()) return it->second;

    // 约 10KB 手册 ≈ 3.8k tokens；llama-server 单槽 4096，留出 user 摘要与输出。
    const size_t kMaxTotalBookBytes =
        static_cast<size_t>(CoachEnvInt("PE_COACH_PLAYBOOK", 20000));
    std::string body;

    const std::string common =
        ReadPlaybookFile("assets/config/coach/_common.txt");
    if (common.empty()) {
        std::cout << "[Coach] 警告: 缺少通用战术库 assets/config/coach/_common.txt"
                  << std::endl;
    } else {
        body += common;
    }

    const std::string mapRel = "assets/config/coach/" + playbookId + ".txt";
    const std::string mapBody = ReadPlaybookFile(mapRel);
    const bool hasDedicated = !mapBody.empty();
    if (!hasDedicated) {
        std::cout << "[Coach] 地图 " << playbookId
                  << " 无专属战术库，仅使用通用规则: "
                  << PathUtils::ResolveAppPath(mapRel) << std::endl;
    } else {
        if (!body.empty() && body.back() != '\n') body.push_back('\n');
        body += mapBody;
    }

    if (body.size() > kMaxTotalBookBytes) {
        size_t cut = body.rfind('\n', kMaxTotalBookBytes);
        if (cut == std::string::npos) cut = kMaxTotalBookBytes;
        body.resize(cut);
        std::cout << "[Coach] 战术库超过 " << kMaxTotalBookBytes
                  << " 字节，已按行截断 (" << playbookId << ")" << std::endl;
    }

    auto inserted = cache.emplace(playbookId, std::move(body));
    std::cout << "[Coach] 战术库就绪(" << playbookId << "): "
              << inserted.first->second.size() << " bytes"
              << (hasDedicated ? "" : " [common only]") << std::endl;
    return inserted.first->second;
}

// system prompt：角色 / 输出契约 / 当前区域表 + 战术手册。
// 内容只由 mapId + playbook 决定，一局内字节稳定，cache_prompt 前缀缓存有效。
std::string BuildSystemPrompt(const CS2DWorld* world,
                              const std::string& mapId,
                              const std::string& playbookId) {
    std::ostringstream o;
    o << "你是 CS2D 战队主教练。只做战术决策，不做瞄准与走位。\n"
      << "你的目标不是复述常识，而是针对**当前局势**给出这一回合最有利的打法：\n"
      << "  1) 先看双方经济：我方穷而敌方更穷 → 可以半起/强起打对方经济；我方穷而敌方富 → 保枪或快打。\n"
      << "  2) 再看信息：敌人最后出现在哪里、我方占了哪些区域、剩余时间够不够转点。\n"
      << "  3) 最后看克制：对面连续压同一侧就换边；对面缺人就用人数优势打点；时间不足就放弃转点直接进。\n"
      << "禁止输出与局势无关的套话；reason 必须点出你依据的是哪条信息。\n"
      << "严格只输出一个 JSON 对象：不要 YAML、不要解释、不要代码块。\n"
      << "示例1（对面减员速推）：{\"intent\":\"rush_b\",\"target\":\"B\",\"tempo\":\"fast\",\"ttl_s\":12,\"reason\":\"敌方减员速推B\",\"slots\":[{\"slot\":0,\"role\":\"entry\",\"area\":\"B_Site\"}]}\n"
      << "示例2（我方穷敌方更穷，半起打经济）：{\"intent\":\"rush_a\",\"target\":\"A\",\"tempo\":\"fast\",\"ttl_s\":10,\"reason\":\"敌更穷强起打A\",\"slots\":[{\"slot\":0,\"role\":\"entry\",\"area\":\"A_Site\"}]}\n"
      << "字段含义：\n"
      << " intent: 只能从 user 行「允许:intent=...」中选，不得使用其它值\n"
      << "   retake_* 仅在 C4 已被安装时使用；save 仅在经济崩溃时使用\n"
      << "   rush_*/split_*/fake 是 T 战术；CT 用 default/stack_*/retake_*\n"
      << " target: A / B / MID / 空；已下包时必须是包点侧\n"
      << " tempo: slow/normal/fast\n"
      << " ttl_s: 指令有效秒数（3~30），场面易变给小值\n"
      << " slots: 可省略，由引擎补足默认槽位。需要指定时最多 5 个，slot 0~4，"
         "area 必须来自可选区域，且不能是出生点\n"
      << " reason: 用一句 20 字以内的短句，仅用于日志\n"
      << "当前地图: " << mapId << "\n";
    if (world) {
        o << "可选区域:";
        for (const auto& a : world->GetAreas()) o << ' ' << a.name;
        o << "\n";
    }

    const std::string& book = LoadCoachPlaybook(playbookId);
    ValidatePlaybookAreasOnce(mapId, book, world);
    if (!book.empty()) {
        o << "\n【战术手册】\n" << StripAreaManifest(book);
    }
    return o.str();
}

// 会变化的短摘要
std::string BuildStateDigest(const CS2DSimulation& game, Team team,
                             const CoachEvent& ev,
                             const std::deque<std::string>& notes,
                             const std::string& lastOrder,
                             const CS2DWorld* world,
                             const std::deque<RoundMemo>& memory,
                             const CoachAllowSet& allow) {
    std::ostringstream o;

    o << "优先级:炸弹>经济>减员>笔记\n";

    const int total = static_cast<int>(game.GetRoundElapsed());
    o << "R" << game.GetRoundNumber() << (team == Team::T ? " T" : " CT")
      << " " << game.GetScoreT() << ":" << game.GetScoreCT()
      << " " << (total / 60) << ":" << (total % 60)
      << " 我" << game.AliveCount(team) << " 敌"
      << game.AliveCount(TeamManager::Opponent(team));
    // ---- 炸弹状态：放在最前面，优先级最高 ----
    o << "\n炸弹:";
    if (game.IsBombDropped()) {
        const std::string da = world ? world->FindAreaAt(game.BombDropX(), game.BombDropY())
                                     : std::string();
        o << "掉落@" << (da.empty() ? "未知" : da);
        if (game.HasBombIntel() && team == Team::CT) o << "(已知位置)";
    } else if (game.IsBombPlanted()) {
        const std::string site = world ? world->FindAreaAt(game.GetBombX(), game.GetBombY())
                                       : std::string();
        o << "已下@" << (site.empty() ? "未知" : site)
          << " 倒计时" << static_cast<int>(game.GetBombTimer()) << "s"
          << " 拆包有钳4s/无钳10s";
    } else if (team == Team::T && game.PlayerHasC4()) {
        o << "未下(玩家携带)";
    } else {
        o << "未下";
    }

    const int avg = game.GetRoundStartEconomy(team);
    const int oppAvg = game.GetRoundStartEconomy(TeamManager::Opponent(team));
    auto econLabel = [](int v) { return v < 1800 ? "穷" : (v < 3500 ? "中" : "富"); };
    o << " 经济" << econLabel(avg)
      << " 购买=" << CS2DSimulation::BuyPlanLabel(game.GetBuyPlan(team));
    // 教练本来就知道双方经济（规则层 DecideBuyPlan 已在用），同步给 LLM 才能做针对性决策
    o << " 敌经济" << econLabel(oppAvg) << "(差" << (avg - oppAvg) << ")";

    // ---- 我方站位分布 + 道具库存（能不能打这一点 / 能不能道具开点）----
    {
        std::map<std::string, int> byArea;
        int util = 0;
        int smoke = 0, flash = 0, molotov = 0, he = 0;
        for (const auto& b : game.GetActors()) {
            if (!b.IsActive() || !b.alive || b.team != team) continue;
            util += b.grenadeCount;
            const std::string a = world ? world->FindAreaAt(b.x, b.y) : std::string();
            if (!a.empty()) ++byArea[a];
            for (int gi = 0; gi < b.grenadeCount && gi < CS2DSimulation::Player::MAX_GRENADES; ++gi) {
                switch (b.grenades[static_cast<size_t>(gi)]) {
                    case WeaponId::GrenadeSmoke:      ++smoke;   break;
                    case WeaponId::GrenadeFlash:      ++flash;   break;
                    case WeaponId::GrenadeMolotov:
                    case WeaponId::GrenadeIncendiary: ++molotov; break;
                    case WeaponId::GrenadeHE:         ++he;      break;
                    default: break;
                }
            }
        }
        o << "\n我方:";
        int shown = 0;
        for (const auto& [name, cnt] : byArea) {
            if (shown++ >= 4) break;
            o << " " << name << "x" << cnt;
        }
        o << " 道具" << util << "枚(烟" << smoke << "闪" << flash
          << "火" << molotov << "雷" << he << ")";
    }

    // ---- 敌方已观测武器构成（去全知：只统计己方曾见/听声/交火识别到的存活敌人主副武器）----
    {
        int rifle = 0, sniper = 0, smg = 0, shotgun = 0, pistol = 0;
        const auto& observed = game.GetObservedEnemyWeapons(team);
        for (const auto& [enemyId, wid] : observed) {
            const CS2DSimulation::Player* ep = game.FindActor(enemyId);
            if (!ep || !ep->IsActive() || !ep->alive || ep->team == team) continue;
            if (wid == WeaponId::None) continue;
            const WeaponDef& def = WeaponDB::Get(wid);
            switch (def.cls) {
                case WeaponClass::Sniper:  ++sniper;  break;
                case WeaponClass::Rifle:   ++rifle;   break;
                case WeaponClass::SMG:     ++smg;     break;
                case WeaponClass::Shotgun: ++shotgun; break;
                default:                   ++pistol;  break;
            }
        }
        o << "\n敌枪(已知):";
        if (sniper) o << " 狙" << sniper;
        if (rifle)  o << " 步枪" << rifle;
        if (smg)    o << " 冲锋" << smg;
        if (shotgun)o << " 霰弹" << shotgun;
        if (pistol) o << " 手枪" << pistol;
        if (!sniper && !rifle && !smg && !shotgun && !pistol) o << " 未知";
    }

    // ---- 对方习惯（来自最近一回合记忆）----
    if (!memory.empty()) {
        const RoundMemo& m = memory.back();
        o << "\n近局: ";
        if (!m.target.empty()) o << "主攻" << m.target << " ";
        if (!m.firstContactArea.empty()) o << "首触" << m.firstContactArea << " ";
        o << (m.won ? "胜" : "负");
    }


    // ---- 敌方分布（按包点威胁度；必须读取己方队伍独立情报）----
    {
        const TacticalIntel& in = game.Intel(team);
        if (in.SiteCount() > 0) {
            o << "\n敌分布:";
            for (int si = 0; si < in.SiteCount(); ++si) {
                const std::string an = in.AreaName(si);
                if (an.empty()) continue;
                o << (si ? " " : " ") << an << "=" << in.Heat(si);
            }
            if (in.ObservationCount() == 0) o << " (暂无情报)";
        }
    }

    // ---- PIX-61 区域控制图摘要（中残局注入，开局 0 秒全未知不占 token）----
    if (ev.type != CoachEventType::RoundStart && game.AreaControl(team).AreaCount() > 0) {
        o << "\n" << game.AreaControl(team).BuildCompactSummary();
    }

    o << "\n敌:";
    bool any = false;
    for (const auto& c : game.GetContactsOfTeam(team)) {
        const std::string area = world ? world->FindAreaAt(c.x, c.y) : std::string();
        if (area.empty()) continue;
        o << " " << area << "x1(" << static_cast<int>(c.age) << "s)";
        any = true;
    }
    if (!any) o << " 未知";

    if (!lastOrder.empty()) o << "\n上条:" << lastOrder;

    // 笔记只参考最新 1 条，且明确标注优先级低于炸弹/经济
    if (!notes.empty()) {
        o << "\n参考笔记(勿覆盖炸弹/经济): " << notes.back();
    }

    o << "\n事件:";
    switch (ev.type) {
        case CoachEventType::RoundStart:    o << "回合开始"; break;
        case CoachEventType::EnemySpotted:  o << "首次接火@" << ev.area; break;
        case CoachEventType::AllyDown:      o << "我方减员@" << ev.area; break;
        case CoachEventType::EnemyDown:     o << "敌方减员@" << ev.area; break;
        case CoachEventType::BombPlanted:   o << "C4已安装@" << ev.area; break;
        case CoachEventType::DefuseStarted: o << "有人在拆包"; break;
        case CoachEventType::DefuseAborted: o << "拆包中断"; break;
        case CoachEventType::TimeLow:       o << "时间不足"; break;
        case CoachEventType::EconomyLow:    o << "经济不足"; break;
        case CoachEventType::HumanDied:     o << "玩家阵亡"; break;
        case CoachEventType::MatchPoint:    o << "赛点"; break;
        case CoachEventType::Heartbeat:     o << "例行检查"; break;
        default: break;
    }
    // ---- 合法闭集（重点卡 intent）----
    o << "\n允许:intent=";
    for (size_t ai = 0; ai < allow.intents.size(); ++ai) {
        if (ai) o << ',';
        o << allow.intents[ai];
    }
    o << " target=";
    for (size_t ai = 0; ai < allow.targets.size(); ++ai) {
        if (ai) o << ',';
        o << (allow.targets[ai].empty() ? "-" : allow.targets[ai]);
    }
    o << " area_n=" << allow.areas.size();

    // ---- 最近 3 回合（结构化一行，不塞死亡坐标）----
    if (!memory.empty()) {
        o << "\n近局:";
        int mk = 0;
        for (auto it = memory.rbegin(); it != memory.rend() && mk < 3; ++it, ++mk) {
            const RoundMemo& m = *it;
            if (mk) o << "; ";
            o << "R" << m.roundNo << ' ' << IntentLabel(m.plan)
              << "->" << (m.target.empty() ? "-" : m.target)
              << (m.won ? " 胜" : " 负");
            if (!m.firstContactArea.empty()) o << " 首触@" << m.firstContactArea;
            if (m.bombPlanted) o << " 已下包";
        }
    }

    return o.str();
}

// 解析 + 游戏侧二次校验
bool ParseCoachPlan(const std::string& raw, TeamPlan& out, const CS2DWorld* world,
                    const CoachAllowSet& allow, float& ttlOut, const char*& rejection) {
    rejection = "json_incomplete";
    const auto bo = raw.find('{');
    const auto bc = raw.rfind('}');
    if (bo == std::string::npos || bc == std::string::npos || bc <= bo) return false;

    rejection = "json_parse";
    MiniJSON::Value root;
    try {
        root = MiniJSON::parse(raw.substr(bo, bc - bo + 1));
    } catch (...) {
        return false;
    }
    if (!root.is_object()) return false;

    TeamPlan plan;
    const bool postPlant = !allow.plantTarget.empty();
    rejection = "field_type";
    if ((root.contains("intent") && !root["intent"].is_string()) ||
        (root.contains("target") && !root["target"].is_string())) return false;
    const auto intent = root.value<std::string>("intent", "");
    plan.target = root.value<std::string>("target", "");
    if (postPlant) {
        rejection = "plant_target";
        if (!plan.target.empty() && plan.target != allow.plantTarget) return false;
        rejection = "plant_intent";
        if (!intent.empty() && !ContainsCI(allow.intents, intent) && Lower(intent) != "default")
            return false;
        plan.intent = allow.plantIntent;
        plan.target = allow.plantTarget;
        plan.reshaped = true;
    } else {
        rejection = allow.saveRequired ? "economy_guard" : "intent_not_allowed";
        if (!ParseIntent(Lower(intent), plan.intent) ||
            !ContainsCI(allow.intents, IntentLabel(plan.intent))) return false;
        rejection = "target_not_allowed";
        if (!ContainsCI(allow.targets, plan.target)) return false;
    }
    rejection = "tempo_not_allowed";
    if (!ParseTempo(Lower(root.value<std::string>("tempo", "")), plan.tempo)) return false;
    plan.reason = root.value<std::string>("reason", "");

    ttlOut = static_cast<float>(root.value<double>("ttl_s", 12.0));
    ttlOut = std::clamp(ttlOut, 3.0f, 30.0f);

    if (!postPlant && root.contains("slots") && root["slots"].is_array()) {
        const auto& arr = root["slots"];
        const size_t n = std::min<size_t>(arr.size(), 5);
        std::array<bool, 5> filled{};
        for (size_t i = 0; i < n; ++i) {
            const auto& sl = arr[i];
            int slot = static_cast<int>(sl.value<double>("slot", static_cast<double>(i)));
            if (slot < 0 || slot > 4 || filled[static_cast<size_t>(slot)]) continue;

            CoachRole role = CoachRole::Support;
            ParseRole(Lower(sl.value<std::string>("role", "")), role);

            std::string area = sl.value<std::string>("area", "");
            if (!area.empty() && !allow.areas.empty() &&
                !ContainsCI(allow.areas, area)) {
                continue;      // 区域不在合法闭集内：跳过这个 slot
            }
            // 出生点不是战术位置：LLM 偶尔会把人全塞回 spawn，直接跳过该 slot
            {
                std::string lower = area;
                for (char& c : lower) {
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                }
                if (lower.find("spawn") != std::string::npos) continue;
            }
            if (!area.empty() && world) {
                std::string canonical;
                for (const auto& a : world->GetAreas()) {
                    if (Lower(a.name) == Lower(area)) { canonical = a.name; break; }
                }
                area = std::move(canonical);   // 统一成引擎里的精确大小写
            }
            if (area.empty()) continue;      // 没有区域就没有意义

            auto& dst = plan.slots[static_cast<size_t>(slot)];
            dst.role      = role;
            dst.area      = area;
            dst.canTrade  = true;
            dst.canRotate = (role == CoachRole::Lurk);
            filled[static_cast<size_t>(slot)] = true;
        }
    }

    // 转点意图已受当前局面白名单约束，目标还必须与意图一致。
    if (plan.intent == PlanIntent::RotateA || plan.intent == PlanIntent::RotateB) {
        rejection = "rotate_target";
        const std::string side = (plan.intent == PlanIntent::RotateA) ? "A" : "B";
        if (plan.target != side) return false;
    }

    out = plan;
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// 换图预热：加载战术库并按当前地图校验区域名
// ---------------------------------------------------------------------------
void CS2DSimulation::CoachWarmupPlaybook() {
    if (!world_) return;
    const std::string& book = LoadCoachPlaybook(playbookId_);
    ValidatePlaybookAreasOnce(mapId_, book, world_.get());
}

// ---------------------------------------------------------------------------
// 训练/蒸馏数据采集：设置环境变量 PE_COACH_DUMP_PROMPTS=<jsonl路径> 时，
// 即使在 --coach=rule 模式下，也会在每个高价值决策点把与线上 100% 一致的
// StateDigest + allow 闭集 + 规则参考答案追加写盘（零玩法副作用，线程安全）。
// ---------------------------------------------------------------------------
static std::string EscapeJsonStr(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

static const char* TempoLabelStr(Tempo tp) {
    switch (tp) {
        case Tempo::Slow: return "slow";
        case Tempo::Fast: return "fast";
        default:          return "normal";
    }
}

static const char* EventLabelStr(CoachEventType ev) {
    switch (ev) {
        case CoachEventType::RoundStart:    return "RoundStart";
        case CoachEventType::BombPlanted:   return "BombPlanted";
        case CoachEventType::DefuseStarted: return "DefuseStarted";
        case CoachEventType::TimeLow:       return "TimeLow";
        case CoachEventType::MatchPoint:    return "MatchPoint";
        default:                            return "Other";
    }
}

static void DumpCoachPromptSample(const std::string& dumpPath,
                                  const std::string& mapId,
                                  const std::string& playbookId,
                                  int roundNo,
                                  Team t,
                                  CoachEventType evType,
                                  const CoachAllowSet& allow,
                                  const std::string& digest,
                                  const TeamPlan& rulePlan) {
    static std::mutex sDumpMutex;
    std::lock_guard<std::mutex> lk(sDumpMutex);
    std::ofstream ofs(dumpPath, std::ios::app | std::ios::binary);
    if (!ofs) return;
    ofs << "{"
        << "\"map\":\"" << EscapeJsonStr(mapId) << "\","
        << "\"playbook\":\"" << EscapeJsonStr(playbookId) << "\","
        << "\"round\":" << roundNo << ","
        << "\"team\":\"" << (t == Team::T ? "T" : "CT") << "\","
        << "\"event\":\"" << EventLabelStr(evType) << "\","
        << "\"post_plant\":" << (allow.plantTarget.empty() ? "false" : "true") << ","
        << "\"plant_target\":\"" << EscapeJsonStr(allow.plantTarget) << "\","
        << "\"save_required\":" << (allow.saveRequired ? "true" : "false") << ","
        << "\"allow_intents\":[";
    for (size_t i = 0; i < allow.intents.size(); ++i) {
        if (i) ofs << ',';
        ofs << "\"" << EscapeJsonStr(allow.intents[i]) << "\"";
    }
    ofs << "],\"allow_targets\":[";
    for (size_t i = 0; i < allow.targets.size(); ++i) {
        if (i) ofs << ',';
        ofs << "\"" << EscapeJsonStr(allow.targets[i]) << "\"";
    }
    ofs << "],\"digest\":\"" << EscapeJsonStr(digest) << "\","
        << "\"rule_plan\":{"
        << "\"intent\":\"" << IntentLabel(rulePlan.intent) << "\","
        << "\"target\":\"" << EscapeJsonStr(rulePlan.target) << "\","
        << "\"tempo\":\"" << TempoLabelStr(rulePlan.tempo) << "\","
        << "\"reason\":\"" << EscapeJsonStr(rulePlan.reason) << "\""
        << "}}\n";
}

std::string CS2DSimulation::GetCoachStyle(Team t) const {
    if (const char* envStyle = std::getenv("PE_COACH_STYLE"); envStyle && *envStyle) {
        const std::string mapped = NormalizeCoachStyle(envStyle);
        if (!mapped.empty()) return mapped;
    }
    const std::string& cfg = (t == Team::T) ? coachStyleT_ : coachStyleCT_;
    const std::string mapped = NormalizeCoachStyle(cfg);
    if (!mapped.empty()) return mapped;
    // auto：按对局种子 + 每 3 回合轮换三大人格，让 AI 战队既有连贯性又有博弈不确定性
    static const char* kStyles[3] = {"稳健", "激进", "诡诈"};
    const unsigned idx = static_cast<unsigned>(coachStyleSeed_ + (round_.RoundNumber() / 3) +
                                               (t == Team::CT ? 1u : 0u)) % 3u;
    return kStyles[idx];
}

// ---------------------------------------------------------------------------
// 发起计划请求
// ---------------------------------------------------------------------------
void CS2DSimulation::CoachTryLlm(Team t, const CoachEvent& ev) {
    const char* dumpEnv = std::getenv("PE_COACH_DUMP_PROMPTS");
    const bool wantDump = (dumpEnv && *dumpEnv);
    const bool wantLlm  = (coachLlmEnabled_ && static_cast<bool>(coachLlm_));
    if (!wantLlm && !wantDump) return;
    if (!world_) return;

    CoachState& st = CoachFor(t);
    auto evName = [](CoachEventType et) -> const char* {
        switch (et) {
            case CoachEventType::RoundStart:    return "round_start";
            case CoachEventType::EnemySpotted:  return "enemy_spotted";
            case CoachEventType::AllyDown:      return "ally_down";
            case CoachEventType::EnemyDown:     return "enemy_down";
            case CoachEventType::BombPlanted:   return "bomb_planted";
            case CoachEventType::DefuseStarted: return "defuse_started";
            case CoachEventType::DefuseAborted: return "defuse_aborted";
            case CoachEventType::TimeLow:       return "time_low";
            case CoachEventType::EconomyLow:    return "economy_low";
            case CoachEventType::HumanDied:     return "human_died";
            case CoachEventType::MatchPoint:    return "match_point";
            default:                            return "heartbeat";
        }
    };
    if (wantLlm && st.llmPending) {      // 同时只允许一个在途请求
        AuditCoach(t, "llm_skip_pending", "skip", evName(ev.type),
                   st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                   st.plan.source, st.plan.intent, st.plan.target, "");
        return;
    }

    const bool compactMode = coachCompactPrompt_ || CoachEnvFlag("PE_COACH_COMPACT_PROMPT", false);

    // 默认只在「回合开始 / 下包后」问 LLM；
    // 0.5B 精简模式下单次仅 ~0.8s 且已充分训练 TimeLow/MatchPoint，因此默认放开这两个中残局事件。
    // PE_COACH_EVENTS=all 可恢复"所有关键事件都问"（A/B 校准用）。
    const bool allEvents = [] {
        const char* v = std::getenv("PE_COACH_EVENTS");
        return v && std::string(v) == "all";
    }();
    switch (ev.type) {
        case CoachEventType::RoundStart:
        case CoachEventType::BombPlanted:
            break;
        case CoachEventType::TimeLow:
        case CoachEventType::MatchPoint:
            if (!allEvents && !compactMode) {
                AuditCoach(t, "llm_skip_event", "skip", evName(ev.type),
                           st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                           st.plan.source, st.plan.intent, st.plan.target, "non_compact");
                return;
            }
            break;
        case CoachEventType::DefuseStarted:
            if (!allEvents) {   // 拆包瞬时事件交由规则层处理
                AuditCoach(t, "llm_skip_event", "skip", evName(ev.type),
                           st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                           st.plan.source, st.plan.intent, st.plan.target, "defuse_rule");
                return;
            }
            break;
        case CoachEventType::Heartbeat:
            AuditCoach(t, "llm_skip_event", "skip", evName(ev.type),
                       st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                       st.plan.source, st.plan.intent, st.plan.target, "heartbeat_rule");
            return;    // 心跳只刷新规则（规则层在 CoachThink 里已跑），不再烧 LLM
        default:
            AuditCoach(t, "llm_skip_event", "skip", evName(ev.type),
                       st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                       st.plan.source, st.plan.intent, st.plan.target, "tactical_rule");
            return;                 // 战术级事件交给规则层
    }

    // 评估加速：只保留回合开始这一次决策（请求数约减半）
    if (coachLlmRoundStartOnly_ && ev.type != CoachEventType::RoundStart) {
        AuditCoach(t, "llm_skip_round_start_only", "skip", evName(ev.type),
                   st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                   st.plan.source, st.plan.intent, st.plan.target, "");
        return;
    }

    const bool plantRuleOnly = CoachEnvFlag("PE_COACH_PLANT_RULE", compactMode);
    if (wantLlm && !wantDump && bombPlanted_ && plantRuleOnly) {
        AuditCoach(t, "llm_skip_plant_rule", "skip", evName(ev.type),
                   st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                   st.plan.source, st.plan.intent, st.plan.target, "");
        return; // 下包后直接交给规则模板（V4 验证胜率更高且省延迟）
    }

    const std::string plantTarget = bombPlanted_ ? CoachBombSite(world_.get(), bombX_, bombY_) : "";
    if (bombPlanted_ && plantTarget.empty()) return;
    const CoachAllowSet allow = BuildAllowSet(t, plantTarget, ShouldSaveNow(t), CanRotateNow(t), world_.get());
    std::string user = BuildStateDigest(*this, t, ev, st.notes,
                                        st.lastOrder, world_.get(),
                                        st.memory, allow);

    if (wantDump) {
        DumpCoachPromptSample(dumpEnv, mapId_, playbookId_, round_.RoundNumber(),
                              t, ev.type, allow, user, st.plan);
        if (!wantLlm) return;
    }

    const bool useV2Style = compactMode && !CoachEnvFlag("PE_COACH_V1_NO_STYLE", false);
    if (useV2Style && plantTarget.empty()) {
        user = "风格:" + GetCoachStyle(t) + "\n" + user;
    }

    if (std::getenv("PIXEL_LOG_COACH_DIGEST")) {
        std::cout << "[CoachDigest] team=" << TeamName(t) << "\n" << user
                  << "\n[/CoachDigest]" << std::endl;
    }

    st.llmPending     = true;
    st.llmWallAt      = std::chrono::steady_clock::now();
    st.llmAnswered    = false;
    st.llmGen         = st.gen;
    st.llmAt          = clockSec_;
    st.llmEventType   = static_cast<int>(ev.type);
    st.llmRoundNo     = round_.RoundNumber();
    st.llmBombPlanted = bombPlanted_;
    st.llmPlantTarget  = plantTarget;
    st.llmAliveT      = AliveCount(Team::T);
    st.llmAliveCT     = AliveCount(Team::CT);

    // 决策对比：记录"发请求这一刻"的规则计划，供事后对照
    st.ruleSnapshot    = st.plan;
    st.hasRuleSnapshot = true;
    st.llmSnapshot     = TeamPlan{};

    const int gen = st.gen;

    if (std::getenv("PIXEL_LOG_COACH_RAW")) {
        std::cout << "[CoachRawReq] " << TeamName(t) << " user_len=" << user.size()
                  << std::endl;
    }
    const std::string system = compactMode
        ? BuildCompactSystemPrompt(mapId_, !plantTarget.empty(), useV2Style)
        : (plantTarget.empty()
               ? BuildSystemPrompt(world_.get(), mapId_, playbookId_)
               : "你是游戏战术教练。炸弹已安装，引擎已确定包点与队员槽位。"
                 "仅输出 JSON：tempo（slow/normal/fast）、ttl_s（3–30 的整数）、"
                 "reason（20 字以内）。结合剩余时间、队员与拆包状态选择节奏。");
    const int defaultTok = compactMode ? 96 : (plantTarget.empty() ? 192 : 80);
    const int tokenBudget = CoachEnvInt("PE_COACH_MAXTOK", defaultTok);
    AuditCoach(t, "llm_request_sent", "llm_req", evName(ev.type),
               st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
               "llm", st.plan.intent, st.plan.target,
               "req_gen=" + std::to_string(gen) + ";style=" + GetCoachStyle(t) +
               ";compact=" + std::string(compactMode ? "1" : "0"));
    coachLlm_(system, user, tokenBudget,
              BuildCoachSchema(allow, compactMode),
              [this, t, gen](const std::string& raw) {
                  if (std::getenv("PIXEL_LOG_COACH_RAW")) {
                      std::cout << "[CoachRaw] " << TeamName(t) << " " << raw
                                << " [/CoachRaw]" << std::endl;
                  }
                  std::lock_guard<std::mutex> lock(coachLlmMutex_);
                  coachLlmResults_.push_back(CoachLlmResult{t, gen, raw});
              });
}

// ---------------------------------------------------------------------------
// 主线程：消费回包
// ---------------------------------------------------------------------------
void CS2DSimulation::CoachDrainLlm() {
    std::vector<CoachLlmResult> got;
    {
        std::lock_guard<std::mutex> lock(coachLlmMutex_);
        got.swap(coachLlmResults_);
    }

    for (const auto& r : got) {
        CoachState& st = CoachFor(r.team);

        // 回包过期：必须先校验代际号，避免迟到旧回包误清除新一轮在途请求的 llmPending
        if (r.gen < st.gen) {
            std::cout << "[Coach] " << TeamName(r.team) << " LLM 回包过期(gen)，丢弃" << std::endl;
            AuditCoach(r.team, "llm_drop_stale_gen", "llm_drop", "none",
                       st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                       st.plan.source, st.plan.intent, st.plan.target,
                       "resp_gen=" + std::to_string(r.gen) + ";cur_gen=" + std::to_string(st.gen));
            TraceCoachDecision(r.team, "stale_gen");
            continue;
        }

        st.llmPending = false;
        st.llmAnswered = true;
        // 墙钟延迟（秒）：runner 里仿真时钟会被"等决策"冻住，不能用 clockSec_ 量
        if (std::getenv("PIXEL_LOG_COACH_RAW")) std::cout << "[CoachWall] " << TeamName(r.team) << " gen=" << r.gen
                  << " age=" << std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - st.llmWallAt).count() / 1000.0
                  << "s ageSim=" << (clockSec_ - st.llmAt) << "s raw=" << r.raw.size() << std::endl;
        st.llmLatencyWall = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - st.llmWallAt)
                                .count() / 1000.0f;

        const std::string plantTarget = bombPlanted_ ? CoachBombSite(world_.get(), bombX_, bombY_) : "";
        if (st.llmRoundNo != round_.RoundNumber() || st.llmBombPlanted != bombPlanted_ ||
            st.llmPlantTarget != plantTarget) {
            std::cout << "[Coach] " << TeamName(r.team) << " LLM 回包状态已变，丢弃" << std::endl;
            AuditCoach(r.team, "llm_drop_stale_state", "llm_drop", "none",
                       st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                       st.plan.source, st.plan.intent, st.plan.target, "");
            TraceCoachDecision(r.team, "stale_state");
            continue;
        }

        // ---- 时效性闸门：决策期间发生了减员，且回包已超过阈值 → 这条计划过期 ----
        {
            const bool  staleOn    = CoachEnvFlag("PE_COACH_STALE", true);
            const float staleAfter = CoachEnvInt("PE_COACH_STALE_MS", 2500) / 1000.0f;
            const bool  aliveChanged = AliveCount(Team::T) != st.llmAliveT ||
                                       AliveCount(Team::CT) != st.llmAliveCT;
            if (staleOn && aliveChanged && st.llmLatencyWall > staleAfter) {
                ++counters_.llmLate;
                std::cout << "[Coach] " << TeamName(r.team) << " LLM 迟到丢弃("
                          << st.llmLatencyWall << "s, 期间有减员)" << std::endl;
                AuditCoach(r.team, "llm_drop_late", "llm_drop", "none",
                           st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                           st.plan.source, st.plan.intent, st.plan.target,
                           "wall_s=" + std::to_string(st.llmLatencyWall));
                TraceCoachDecision(r.team, "late");
                continue;
            }
        }
        if (r.raw.empty()) {
            std::cout << "[Coach] " << TeamName(r.team) << " LLM 无回复，沿用规则计划" << std::endl;
            AuditCoach(r.team, "llm_drop_empty", "llm_drop", "none",
                       st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                       st.plan.source, st.plan.intent, st.plan.target, "");
            TraceCoachDecision(r.team, "empty");
            continue;
        }

        // 回包时用「当前」局面重建闭集（发请求后局面可能已变）
        const CoachAllowSet allow = BuildAllowSet(r.team, plantTarget, ShouldSaveNow(r.team),
                                                  CanRotateNow(r.team), world_.get());

        TeamPlan plan;
        float ttl = 12.0f;
        const char* rejection = "";
        if (!ParseCoachPlan(r.raw, plan, world_.get(), allow, ttl, rejection)) {
            std::cout << "[CoachReject] team=" << TeamName(r.team) << " event=" << st.llmEventType
                      << " reason=" << rejection << " bytes=" << r.raw.size() << std::endl;
            AuditCoach(r.team, "llm_drop_parse_invalid", "llm_drop", "none",
                       st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                       st.plan.source, st.plan.intent, st.plan.target,
                       rejection ? rejection : "parse_error");
            TraceCoachDecision(r.team, "invalid");
            continue;
        }

        // 输出预算收紧后，reason 只留短句
        {
            const int maxChars = CoachEnvInt("PE_COACH_REASON_CHARS", 20);
            if (maxChars > 0) plan.reason = TruncateUtf8(plan.reason, static_cast<size_t>(maxChars));
        }

        if (!plantTarget.empty() && !ApplySlotTemplate(r.team, plan)) {
            // 地图的 T 方守包卡使用 Default@A/B 键。
            TeamPlan siteTemplate = plan;
            siteTemplate.intent = PlanIntent::Default;
            if (r.team != Team::T || !ApplySlotTemplate(r.team, siteTemplate)) {
                std::cout << "[CoachReject] team=" << TeamName(r.team)
                          << " reason=missing_plant_template site=" << plantTarget << std::endl;
                AuditCoach(r.team, "llm_drop_missing_plant_tpl", "llm_drop", "none",
                           st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                           "llm", plan.intent, plan.target, plantTarget);
                TraceCoachDecision(r.team, "invalid_consistency");
                continue;
            }
            plan.slots = std::move(siteTemplate.slots);
        }

        if (plan.intent == PlanIntent::RotateA || plan.intent == PlanIntent::RotateB) {
            if (ApplySlotTemplate(r.team, plan)) plan.reshaped = true;
        }

        // ---- 只改 target、槽位不变 = 没有实际效果：视为 no-op，保留规则计划 ----
        if (st.hasRuleSnapshot && plan.target != st.ruleSnapshot.target &&
            CoachSlotsEqual(plan, st.ruleSnapshot)) {
            std::cout << "[Coach] " << TeamName(r.team)
                      << " LLM 只改 target(" << plan.target
                      << ")、槽位未变 → 视为 no-op，保留规则计划" << std::endl;
            st.llmSnapshot = plan;
            AuditCoach(r.team, "llm_drop_noop_target", "llm_drop", "none",
                       st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                       "llm", plan.intent, plan.target, "");
            TraceCoachDecision(r.team, "noop_target");
            continue;
        }

        // ---- 计划自洽：compact 模式若全部槽位为空也需先套用模板，避免沿用旧 intent 槽位 ----
        const bool allSlotsEmpty = std::all_of(plan.slots.begin(), plan.slots.end(),
                                               [](const SlotOrder& s) { return s.area.empty(); });
        if (allSlotsEmpty) {
            if (ApplySlotTemplate(r.team, plan)) plan.reshaped = true;
        }
        if (!PlanTargetConsistent(r.team, plan)) {
            if (!ApplySlotTemplate(r.team, plan) || !PlanTargetConsistent(r.team, plan)) {
                std::cout << "[Coach] " << TeamName(r.team)
                          << " LLM 计划不自洽(target=" << plan.target
                          << " 与槽位不匹配) → 沿用规则" << std::endl;
                st.llmSnapshot = plan;
                AuditCoach(r.team, "llm_drop_inconsistent", "llm_drop", "none",
                           st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                           "llm", plan.intent, plan.target, "");
                TraceCoachDecision(r.team, "invalid_consistency");
                continue;
            }
            plan.reshaped = true;
        }

        // 提前标明来源为 llm，便于 SanitizeCoachPlan 识别 V2 多风格 CT 策略性赌点
        plan.source = "llm";

        // 开局无任何实时情报时，净化 0.5B 偶发编造“点空/仅1人/C4掉”的播报幻觉
        if (st.llmEventType == static_cast<int>(CoachEventType::RoundStart) &&
            IntelFor(r.team).ObservationCount() == 0 && !bombDropped_) {
            static const char* kHallucTokens[] = {
                "点空", "空点", "仅1人", "仅一人", "C4掉", "包掉", "没人"
            };
            bool hasHalluc = false;
            for (const char* tok : kHallucTokens) {
                if (plan.reason.find(tok) != std::string::npos) {
                    hasHalluc = true;
                    break;
                }
            }
            if (hasHalluc) {
                const std::string rawReason = plan.reason;
                switch (plan.intent) {
                    case PlanIntent::RushA:   plan.reason = "开局提速强攻A点撕开防线"; break;
                    case PlanIntent::RushB:   plan.reason = "开局提速强攻B点撕开防线"; break;
                    case PlanIntent::SplitA:  plan.reason = "道具配合中路夹击A点"; break;
                    case PlanIntent::SplitB:  plan.reason = "道具配合中路夹击B点"; break;
                    case PlanIntent::FakeThenOther: plan.reason = "佯攻骗回防，伺机转另一侧"; break;
                    case PlanIntent::StackA:  plan.reason = "开局重兵设伏A点抓反清"; break;
                    case PlanIntent::StackB:  plan.reason = "开局重兵设伏B点抓反清"; break;
                    default:                  plan.reason = "开局默认控图先换信息"; break;
                }
                AuditCoach(r.team, "llm_halluc_cleaned", "sanitize", "round_start",
                           "llm", plan.intent, plan.target, st.stickyLlm,
                           "llm", plan.intent, plan.target, rawReason);
            }
        }

        // 防单点 / 防连续同侧：LLM 可能因上一局 A 赢了而一直压 A。
        SanitizeCoachPlan(r.team, plan);

        // TTL 下限：开局 18s / 下包·拆包 12s / 其它 10s
        {
            float floorTtl = 10.0f;
            if (st.llmEventType == static_cast<int>(CoachEventType::RoundStart))      floorTtl = 18.0f;
            else if (st.llmEventType == static_cast<int>(CoachEventType::BombPlanted) ||
                     st.llmEventType == static_cast<int>(CoachEventType::DefuseStarted)) floorTtl = 12.0f;
            ttl = std::min(30.0f, std::max(ttl, floorTtl));
        }

        // LLM 常常只给 1-2 个槽位：空缺槽位用当前计划（规则分兵）补齐，
        // 否则 ApplyPlan 会把没写到的 BOT 目标清空 → 站桩发呆。
        for (size_t si = 0; si < plan.slots.size(); ++si) {
            if (!plan.slots[si].area.empty()) continue;
            if (st.plan.valid && !st.plan.slots[si].area.empty()) {
                plan.slots[si] = st.plan.slots[si];
            }
        }
        ++counters_.llmPlans;

        const std::string prevSrc = st.plan.source;
        const PlanIntent prevIntent = st.plan.intent;
        const std::string prevTarget = st.plan.target;
        const bool prevSticky = st.stickyLlm;

        st.llmSnapshot = plan;
        plan.source      = "llm";     // 评估用：这条计划来自模型
        plan.latencyWall = st.llmLatencyWall;
        plan.gen       = st.gen;
        plan.createdAt = clockSec_;
        plan.expiresAt = clockSec_ + ttl;      // 由模型给的 ttl_s 决定
        plan.valid     = true;
        if (plan.intent == PlanIntent::RotateA || plan.intent == PlanIntent::RotateB) {
            const std::string& previous = st.plan.target;
            st.rotateFrom = (previous == "A" || previous == "B")
                ? previous : (plan.target == "A" ? "B" : "A");
            st.rotateTo = plan.target;
            st.rotateAt = clockSec_;
            st.lastAttackSide = plan.target;
        }
        st.planExpiresAt = plan.expiresAt;
        st.plan   = plan;
        st.reason = plan.reason;
        st.buyPlan = (plan.intent == PlanIntent::Save)
                         ? BuyPlan::Eco
                         : DecideBuyPlan(r.team);
        st.stickyLlm = true;       // LLM owns plan until expiry/critical

        {   // 记录上一条指令，供下一次 prompt 使用
            std::ostringstream o;
            o << IntentLabel(plan.intent);
            if (!plan.target.empty()) o << "->" << plan.target;
            st.lastOrder = o.str();
        }

        std::cout << "[Coach] " << TeamName(r.team) << " LLM("
                  << (clockSec_ - st.llmAt) << "s, ttl=" << static_cast<int>(ttl) << "s) -> "
                  << IntentLabel(plan.intent)
                  << " 目标=" << (plan.target.empty() ? "-" : plan.target)
                  << " | " << plan.reason << " [sticky]" << std::endl;
        AuditCoach(r.team, "llm_applied", "llm_apply", "none",
                   prevSrc, prevIntent, prevTarget, prevSticky,
                   "llm", plan.intent, plan.target,
                   "wall_s=" + std::to_string(st.llmLatencyWall) +
                   ";ttl=" + std::to_string(static_cast<int>(ttl)) +
                   ";reshaped=" + std::string(plan.reshaped ? "1" : "0"));
        TraceCoachDecision(r.team, "applied");

        CoachApplyPlan(r.team);
        if (coachBroadcastCb_ && !plan.reason.empty()) {
            coachBroadcastCb_(r.team, GetCoachStyle(r.team), plan.reason, true);
        }
    }

    // 超时兜底
    for (Team t : {Team::T, Team::CT}) {
        CoachState& st = CoachFor(t);
        const float deadline =
            (st.llmEventType == static_cast<int>(CoachEventType::RoundStart)) ? 7.0f : 4.0f;
        if (st.llmPending && clockSec_ - st.llmAt > deadline) {
            st.llmPending = false;
            st.llmAnswered = true;
            std::cout << "[Coach] " << TeamName(t) << " LLM 超时，沿用规则计划" << std::endl;
            AuditCoach(t, "llm_timeout", "llm_drop", "none",
                       st.plan.source, st.plan.intent, st.plan.target, st.stickyLlm,
                       st.plan.source, st.plan.intent, st.plan.target,
                       "deadline=" + std::to_string(static_cast<int>(deadline)));
            TraceCoachDecision(t, "timeout");
        }
    }
}
