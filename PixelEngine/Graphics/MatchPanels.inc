// Scoreboard and match report share the same compact, steel visual language.
// Included by GameUI.cpp so both surfaces reuse the existing GameUI resources.
namespace {
using MatchPanelRow = GameUI::InGameCtx::ScoreRowView;
using MatchRows = std::vector<const MatchPanelRow*>;

MatchRows RankedMatchRows(const std::vector<MatchPanelRow>& source, int team = -1) {
    MatchRows rows;
    for (const auto& r : source)
        if (team == -1 || r.team == team) rows.push_back(&r);
    std::stable_sort(rows.begin(), rows.end(), [](const auto* a, const auto* b) {
        if (a->kills != b->kills) return a->kills > b->kills;
        if (a->deaths != b->deaths) return a->deaths < b->deaths;
        return a->name < b->name;
    });
    return rows;
}

ImU32 MatchTeamInk(Team team, int alpha = 255) {
    const auto c = GetTeamVisualStyle(team).accent;
    return IM_COL32(c.r, c.g, c.b, alpha);
}

struct MatchPanelPainter {
    ImGuiUI* ui;
    ImDrawList* draw;
    static constexpr ImU32 bright = IM_COL32(233, 239, 244, 255);
    static constexpr ImU32 muted = IM_COL32(161, 178, 192, 255);
    static constexpr ImU32 subdued = IM_COL32(111, 134, 152, 255);
    static constexpr ImU32 gold = IM_COL32(248, 206, 125, 255);

    ImFont* font(float units) const {
        auto* f = ui ? ui->GetFont(static_cast<int>(units)) : nullptr;
        return f ? f : ImGui::GetFont();
    }
    float width(const std::string& value, float units) const {
        return font(units)->CalcTextSizeA(UI(units), 1e9f, 0, value.c_str()).x;
    }
    std::string fit(std::string value, float units, float maxW) const {
        if (maxW <= 0) return {};
        if (width(value, units) <= maxW) return value;
        const std::string ellipsis = "…";
        if (width(ellipsis, units) > maxW) return {};
        do {
            size_t end = value.size() - 1;
            while (end > 0 && (static_cast<unsigned char>(value[end]) & 0xc0) == 0x80) --end;
            value.resize(end);
        } while (!value.empty() && width(value + ellipsis, units) > maxW);
        return value + ellipsis;
    }
    void text(const std::string& value, float x, float y, float units, ImU32 ink = bright,
              float align = 0.f, float maxW = 1e9f) const {
        auto clipped = fit(value, units, maxW);
        draw->AddText(font(units), UI(units),
                      ImVec2(x - width(clipped, units) * align, y), ink, clipped.c_str());
    }
    void line(float x, float y, float w, ImU32 ink = IM_COL32(154, 177, 195, 35)) const {
        draw->AddLine(ImVec2(x,y), ImVec2(x+w,y), ink, std::max(1.f, UI(1)));
    }
    void tile(float x, float y, float w, float h, ImU32 fill = IM_COL32(26, 35, 46, 250)) const {
        draw->AddRectFilled(ImVec2(x,y), ImVec2(x+w,y+h), fill, UI(6));
        draw->AddRect(ImVec2(x,y), ImVec2(x+w,y+h), IM_COL32(157,183,204,36), UI(6));
    }
    void emblem(Team team, float x, float y, float r) const {
        const ImU32 c = MatchTeamInk(team);
        if (team == Team::T)
            draw->AddQuadFilled(ImVec2(x,y-r), ImVec2(x+r,y), ImVec2(x,y+r), ImVec2(x-r,y), c);
        else
            draw->AddCircleFilled(ImVec2(x,y), r, c);
    }
    void panel(ImVec2 a, ImVec2 b, ImU32 accent) const {
        draw->AddRectFilled(ImVec2(a.x-UI(4),a.y+UI(7)), ImVec2(b.x+UI(4),b.y+UI(10)),
                            IM_COL32(0,0,0,110), UI(12));
        // Opaque-enough slate prevents map clutter showing through text.
        draw->AddRectFilled(a,b,IM_COL32(14,21,29,244),UI(9));
        draw->AddRect(a,b,IM_COL32(130,158,177,90),UI(9),0,std::max(1.f,UI(1)));
        draw->AddLine(ImVec2(a.x+UI(8),a.y+UI(1)),ImVec2(b.x-UI(8),a.y+UI(1)),accent,UI(2));
        const float n = UI(14);
        draw->AddLine(ImVec2(a.x+UI(8),a.y+UI(9)),ImVec2(a.x+UI(8)+n,a.y+UI(9)),IM_COL32(214,229,241,60));
        draw->AddLine(ImVec2(b.x-UI(8)-n,b.y-UI(9)),ImVec2(b.x-UI(8),b.y-UI(9)),IM_COL32(214,229,241,60));
    }
};

std::string RatioText(const MatchPanelRow& r) {
    char text[24];
    std::snprintf(text, sizeof(text), "%.2f", static_cast<float>(r.kills) / std::max(1, r.deaths));
    return text;
}

std::string MatchClock(int seconds) {
    char text[24];
    seconds = std::max(0, seconds);
    std::snprintf(text,sizeof(text),"%02d:%02d", seconds/60,seconds%60);
    return text;
}

// Team/FFA panels use one row painter with compact columns for the final report.
float DrawMatchRoster(const MatchPanelPainter& p, const MatchRows& rows,
                      Team team, const char* title, float x, float y, float w,
                      float rowH, bool compact, bool ffa, bool finalReport,
                      const MatchPanelRow* mvp = nullptr) {
    const ImU32 accent = ffa ? MatchPanelPainter::gold : MatchTeamInk(team);
    auto* dl = p.draw;
    const float header = UI(44), labels = UI(31);
    dl->AddRectFilled(ImVec2(x,y),ImVec2(x+w,y+header),IM_COL32(30,43,56,255),UI(4),ImDrawFlags_RoundCornersTop);
    dl->AddRectFilled(ImVec2(x,y),ImVec2(x+UI(3),y+header),accent,UI(1.5f));
    if (!ffa) p.emblem(team, x+UI(17), y+header*.5f, UI(6));
    p.text(title,x+UI(ffa?14:31),y+UI(10),23,accent,0,w*.50f);
    int alive=0;
    for (const auto* row:rows) alive += row->alive ? 1 : 0;
    const std::string summary = finalReport || ffa ? std::to_string(rows.size())+" 人"
        : std::to_string(alive)+"/"+std::to_string(rows.size())+" 存活";
    p.text(summary,x+w-UI(13),y+UI(13),18,MatchPanelPainter::muted,1);
    const float headY=y+header;
    dl->AddRectFilled(ImVec2(x,headY),ImVec2(x+w,headY+labels),IM_COL32(20,29,38,255));
    const float rankX=x+w*.043f, nameX=x+w*.102f;
    const float killX=x+w*(compact?.64f:.47f), deathX=x+w*(compact?.77f:.57f);
    const float ratioX=x+w*(compact?.92f:.66f);
    const float moneyX=x+w*.77f, aliveX=x+w*.865f, pingX=x+w*.96f;
    p.text("#",rankX,headY+UI(6),17,MatchPanelPainter::subdued,.5f);
    p.text("玩家",nameX,headY+UI(6),18,MatchPanelPainter::muted);
    p.text("击杀",killX,headY+UI(6),18,MatchPanelPainter::muted,.5f);
    p.text("死亡",deathX,headY+UI(6),18,MatchPanelPainter::muted,.5f);
    p.text("K/D",ratioX,headY+UI(6),18,MatchPanelPainter::muted,.5f);
    if (!compact) {
        p.text("余额",moneyX,headY+UI(6),18,MatchPanelPainter::muted,.5f);
        p.text("状态",aliveX,headY+UI(6),18,MatchPanelPainter::muted,.5f);
        p.text("PING",pingX,headY+UI(6),18,MatchPanelPainter::muted,1);
    }
    float ry=headY+labels;
    const float bodySize = std::clamp(rowH/g_uiScale - 10.f, 15.f, 24.f);
    if (rows.empty()) {
        dl->AddRectFilled(ImVec2(x,ry),ImVec2(x+w,ry+rowH),IM_COL32(24,32,41,240));
        p.text("暂无玩家",x+w*.5f,ry+(rowH-UI(bodySize))*.5f,bodySize,MatchPanelPainter::subdued,.5f);
        ry+=rowH;
    }
    for (size_t i=0;i<rows.size();++i) {
        const auto& r=*rows[i];
        const bool star=rows[i]==mvp && r.kills>0;
        const float ty=ry+(rowH-UI(bodySize))*.5f;
        const ImU32 rowAccent=ffa?MatchPanelPainter::gold:accent;
        const ImU32 fill = r.isPlayer ? IM_COL32(52,73,87,255)
            : i%2==0 ? IM_COL32(24,33,43,250) : IM_COL32(20,29,38,250);
        dl->AddRectFilled(ImVec2(x,ry),ImVec2(x+w,ry+rowH),fill);
        if (r.isPlayer) {
            dl->AddRectFilled(ImVec2(x,ry),ImVec2(x+UI(3),ry+rowH),rowAccent);
            dl->AddRect(ImVec2(x,ry),ImVec2(x+w,ry+rowH),IM_COL32(155,201,220,65));
        } else p.line(x,ry+rowH,w,IM_COL32(142,163,178,18));
        const ImU32 nameInk=r.isPlayer ? IM_COL32(228,250,253,255) :
            (finalReport || r.alive ? MatchPanelPainter::bright : MatchPanelPainter::muted);
        p.text(std::to_string(i+1),rankX,ty,bodySize,star?MatchPanelPainter::gold:MatchPanelPainter::subdued,.5f);
        std::string tag=r.isPlayer?"你":r.isBot?"BOT":"";
        if (r.isPlayer && r.name=="你") tag.clear();
        const float nameEnd=killX-w*(compact?.075f:.060f);
        const float tagW=tag.empty()?0.f:p.width(tag,15)+UI(10);
        const float mvpW=star?UI(39):0.f;
        p.text(r.name,nameX,ty,bodySize,nameInk,0,nameEnd-nameX-tagW-mvpW-UI(5));
        if (!tag.empty()) {
            const float tx=nameEnd-tagW;
            p.tile(tx,ry+(rowH-UI(21))*.5f,tagW,UI(21),r.isPlayer?IM_COL32(60,92,105,255):IM_COL32(40,53,63,255));
            p.text(tag,tx+tagW*.5f,ry+(rowH-UI(15))*.5f,15,r.isPlayer?IM_COL32(198,240,247,255):MatchPanelPainter::muted,.5f);
        }
        if(star) p.text("MVP",nameEnd-tagW-mvpW-UI(3),ry+(rowH-UI(16))*.5f,16,MatchPanelPainter::gold);
        p.text(std::to_string(r.kills),killX,ty,bodySize,r.isPlayer?MatchPanelPainter::gold:MatchPanelPainter::bright,.5f);
        p.text(std::to_string(r.deaths),deathX,ty,bodySize,MatchPanelPainter::muted,.5f);
        p.text(RatioText(r),ratioX,ty,bodySize,MatchPanelPainter::muted,.5f);
        if(!compact) {
            p.text("$"+std::to_string(r.money),moneyX,ty,bodySize,MatchPanelPainter::muted,.5f);
            p.text(r.alive?"存活":"阵亡",aliveX,ty,bodySize,
                r.alive?IM_COL32(124,214,168,255):IM_COL32(217,131,126,255),.5f);
            const std::string ping=r.isBot?"BOT":r.pingMs>=0?std::to_string(r.pingMs)+" ms":"-";
            const ImU32 pingInk=r.isBot||r.pingMs<0?MatchPanelPainter::subdued:
                r.pingMs>=120?IM_COL32(231,135,122,255):r.pingMs>=60?MatchPanelPainter::gold:IM_COL32(140,205,173,255);
            p.text(ping,pingX,ty,bodySize,pingInk,1,w*.09f);
        }
        ry+=rowH;
    }
    return ry;
}

void DrawMatchHeaderScore(const MatchPanelPainter& p,float x,float y,float w,float h,
                          int tScore,int ctScore,const std::string& title,const std::string& caption,
                          bool ffa,int personalKills,int personalRank) {
    auto* dl=p.draw;
    const float cx=x+w*.5f;
    dl->AddRectFilledMultiColor(ImVec2(x,y),ImVec2(x+w*.5f,y+h),
        IM_COL32(65,46,31,255),IM_COL32(26,34,44,255),IM_COL32(20,29,38,255),IM_COL32(44,35,30,255));
    dl->AddRectFilledMultiColor(ImVec2(x+w*.5f,y),ImVec2(x+w,y+h),
        IM_COL32(26,34,44,255),IM_COL32(31,55,78,255),IM_COL32(22,39,54,255),IM_COL32(20,29,38,255));
    dl->AddQuadFilled(ImVec2(x,y),ImVec2(x+w*.23f,y),ImVec2(x+w*.17f,y+h),ImVec2(x,y+h),
        IM_COL32(226,166,99,10));
    dl->AddQuadFilled(ImVec2(x+w*.77f,y),ImVec2(x+w,y),ImVec2(x+w,y+h),ImVec2(x+w*.83f,y+h),
        IM_COL32(126,186,243,12));
    p.line(x,y+h,w,IM_COL32(153,179,197,70));
    if(!ffa) {
        const float left=x+w*.18f,right=x+w*.82f;
        p.emblem(Team::T,left-UI(15),y+UI(23),UI(6));
        p.text("T",left+UI(1),y+UI(11),24,MatchTeamInk(Team::T));
        p.emblem(Team::CT,right-UI(23),y+UI(23),UI(6));
        p.text("CT",right-UI(8),y+UI(11),24,MatchTeamInk(Team::CT));
        p.text(std::to_string(tScore),left,y+UI(36),52,MatchTeamInk(Team::T),.5f);
        p.text(std::to_string(ctScore),right,y+UI(36),52,MatchTeamInk(Team::CT),.5f);
    } else {
        p.text("击杀",x+w*.18f,y+UI(11),22,MatchPanelPainter::muted,.5f);
        p.text(std::to_string(personalKills),x+w*.18f,y+UI(36),52,MatchPanelPainter::gold,.5f);
        p.text("排名",x+w*.82f,y+UI(11),22,MatchPanelPainter::muted,.5f);
        p.text(personalRank>0?"#"+std::to_string(personalRank):"-",x+w*.82f,y+UI(36),52,MatchPanelPainter::gold,.5f);
    }
    p.text(title,cx,y+UI(18),35,MatchPanelPainter::bright,.5f,w*.40f);
    p.text(caption,cx,y+UI(65),20,MatchPanelPainter::muted,.5f,w*.43f);
}

void DrawScoreboardPanel(ImGuiUI* ui,const GameUI::InGameCtx& ctx,float vpW,float vpH,
                         const KeyBindings& controls) {
    const auto* vp=ImGui::GetMainViewport();
    const bool ffa=ctx.playerTeam==Team::None;
    const auto all=RankedMatchRows(ctx.scoreRows);
    const auto tRows=RankedMatchRows(ctx.scoreRows,1),ctRows=RankedMatchRows(ctx.scoreRows,2);
    const auto* mvp=all.empty()?nullptr:all.front();
    int rank=0;
    for(size_t i=0;i<all.size();++i) if(all[i]->isPlayer) rank=static_cast<int>(i+1);
    const float w=ScoreboardPanelWidth(vpW,vpH);
    const size_t count=ffa?std::max<size_t>(1,all.size()):
        std::max<size_t>(1,tRows.size())+std::max<size_t>(1,ctRows.size());
    const float frame=UI(ffa?286:374);
    const float h=std::min(vp->WorkSize.y-UI(46),frame+UI(40)*count);
    const float rowH=std::min(UI(40),std::max(UI(16),(h-frame)/std::max<size_t>(1,count)));
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x+(vp->WorkSize.x-w)*.5f,vp->WorkPos.y+(vp->WorkSize.y-h)*.5f));
    ImGui::SetNextWindowSize(ImVec2(w,h));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0);
    ImGui::Begin("##Scoreboard",nullptr,
        ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|
        ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoInputs|
        ImGuiWindowFlags_NoBringToFrontOnFocus);
    // NoBringToFrontOnFocus is correct for input, but this child is always drawn after game HUD.
    auto* dl=ImGui::GetWindowDrawList();
    MatchPanelPainter p{ui,dl};
    const ImVec2 pos=ImGui::GetWindowPos();
    p.panel(pos,ImVec2(pos.x+w,pos.y+h),IM_COL32(218,188,132,180));
    const float x=pos.x+UI(15), y=pos.y+UI(13), bw=w-UI(30);
    p.text("MATCH / LIVE",x+UI(2),y,16,MatchPanelPainter::subdued);
    p.text(ctx.mapName,x+bw-UI(2),y,18,MatchPanelPainter::muted,1,bw*.46f);
    const std::string mode=ffa?"自由死斗":ctx.objective==1?"爆破模式":"团队对抗";
    DrawMatchHeaderScore(p,x,y+UI(26),bw,UI(110),ctx.scoreT,ctx.scoreCT,"实时战绩",
        mode+(ffa?"":"  /  第 "+std::to_string(ctx.roundNumber)+" 回合")+"  ·  "+MatchClock(ctx.roundRemainingSec),
        ffa,ctx.kills,rank);
    float ty=y+UI(150);
    if(ffa) {
        ty=DrawMatchRoster(p,all,Team::None,"个人排行榜",x,ty,bw,rowH,false,true,false,mvp);
    } else {
        ty=DrawMatchRoster(p,tRows,Team::T,"恐怖分子  /  T",x,ty,bw,rowH,false,false,false,mvp);
        ty=DrawMatchRoster(p,ctRows,Team::CT,"反恐精英  /  CT",x,ty+UI(10),bw,rowH,false,false,false,mvp);
    }
    const float foot=pos.y+h-UI(38);
    p.line(x,foot,bw);
    p.text(controls[GameAction::Scoreboard].Label()+"  松开关闭",x+UI(3),foot+UI(10),18,MatchPanelPainter::muted);
    p.text(ffa?"个人最佳连杀  "+std::to_string(ctx.dmPersonalBest):"排序  ·  击杀 / 死亡",
           x+bw-UI(3),foot+UI(10),18,MatchPanelPainter::subdued,1,bw*.48f);
    ImGui::End();
    ImGui::PopStyleVar(2);
}
} // namespace

void GameUI::DrawMatchEnd(const MatchEndCtx& ctx, const Actions& actions) {
    const auto* vp=ImGui::GetMainViewport();
    auto* bg=ImGui::GetBackgroundDrawList();
    bg->AddRectFilledMultiColor(vp->WorkPos,ImVec2(vp->WorkPos.x+vp->WorkSize.x,vp->WorkPos.y+vp->WorkSize.y),
        IM_COL32(6,10,15,205),IM_COL32(6,10,15,205),IM_COL32(6,10,15,235),IM_COL32(6,10,15,235));
    const bool ffa=ctx.deathmatch;
    const auto all=RankedMatchRows(ctx.rows);
    const auto tRows=RankedMatchRows(ctx.rows,1),ctRows=RankedMatchRows(ctx.rows,2);
    const auto* mvp=all.empty()?nullptr:all.front();
    const MatchPanelRow* player=nullptr;
    int rank=0;
    for(size_t i=0;i<all.size();++i)if(all[i]->isPlayer){player=all[i];rank=static_cast<int>(i+1);break;}
    const Team winner=ctx.winner==1?Team::T:ctx.winner==2?Team::CT:Team::None;
    const ImU32 resultInk=ffa||ctx.practice?MatchPanelPainter::gold:MatchTeamInk(winner);
    std::string verdict=ctx.practice?"训练结束":ffa?(rank==1?"个人第一":"死斗结束"):
        winner==Team::None?"平局":ctx.playerTeamKnown?
        (ctx.playerTeam==ctx.winner?"胜 利":"失 利"):(winner==Team::T?"恐怖分子胜利":"反恐精英胜利");
    const std::string mode=ctx.practice?"自由训练":ffa?"自由死斗":ctx.bombMode?"爆破模式":"团队歼灭";
    std::string sub=mode;
    if(!ctx.mapName.empty()) sub+="  /  "+ctx.mapName;
    if(!ffa&&!ctx.practice) sub+="  ·  "+std::to_string(ctx.roundCount)+" 回合";
    const float w=std::min(UI(1350),vp->WorkSize.x-UI(44));
    const bool split=!ffa && w>=UI(850);
    const size_t count=ffa?std::max<size_t>(1,all.size()):split?
        std::max({size_t(1),tRows.size(),ctRows.size()}):std::max<size_t>(1,tRows.size())+std::max<size_t>(1,ctRows.size());
    const float frame=UI(split||ffa?508:596);
    const float h=std::min(vp->WorkSize.y-UI(42),std::max(UI(630),frame+UI(40)*count));
    const float rowH=std::min(UI(40),std::max(UI(17),(h-frame)/std::max<size_t>(1,count)));
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x+vp->WorkSize.x*.5f,vp->WorkPos.y+vp->WorkSize.y*.5f),ImGuiCond_Always,ImVec2(.5f,.5f));
    ImGui::SetNextWindowSize(ImVec2(w,h),ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,UI(9));
    ImGui::Begin("##matchEnd",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
        ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollWithMouse);
    const ImVec2 pos=ImGui::GetWindowPos();
    auto* dl=ImGui::GetWindowDrawList();
    MatchPanelPainter p{imGuiUI_,dl};
    p.panel(pos,ImVec2(pos.x+w,pos.y+h),resultInk);
    const float x=pos.x+UI(18),y=pos.y+UI(15),bw=w-UI(36),cx=pos.x+w*.5f;
    p.text("MATCH / COMPLETE",x+UI(4),y,17,MatchPanelPainter::subdued);
    p.text("比赛结算",x+bw-UI(4),y,20,MatchPanelPainter::muted,1);
    // Hero: restrained angled panel, team-coded scores and an unambiguous local outcome.
    const float heroY=y+UI(30),heroH=UI(157);
    dl->AddRectFilledMultiColor(ImVec2(x,heroY),ImVec2(x+bw*.5f,heroY+heroH),
        IM_COL32(71,50,32,255),IM_COL32(28,38,48,255),IM_COL32(21,30,40,255),IM_COL32(43,36,30,255));
    dl->AddRectFilledMultiColor(ImVec2(x+bw*.5f,heroY),ImVec2(x+bw,heroY+heroH),
        IM_COL32(28,38,48,255),IM_COL32(28,56,82,255),IM_COL32(20,37,52,255),IM_COL32(21,30,40,255));
    dl->AddQuadFilled(ImVec2(x,heroY),ImVec2(x+bw*.26f,heroY),ImVec2(x+bw*.17f,heroY+heroH),ImVec2(x,heroY+heroH),IM_COL32(249,196,115,10));
    dl->AddQuadFilled(ImVec2(x+bw*.74f,heroY),ImVec2(x+bw,heroY),ImVec2(x+bw,heroY+heroH),ImVec2(x+bw*.83f,heroY+heroH),IM_COL32(117,180,241,12));
    p.text(verdict,cx,heroY+UI(14),52,resultInk,.5f,bw*.48f);
    const std::string winnerLabel=winner==Team::T?"恐怖分子获胜":winner==Team::CT?"反恐精英获胜":"双方战平";
    p.text(ffa?"个人排名 / 最终战绩":ctx.practice?"自由练习完成":winnerLabel,cx,heroY+UI(77),23,MatchPanelPainter::bright,.5f,bw*.44f);
    p.text(sub,cx,heroY+UI(116),20,MatchPanelPainter::muted,.5f,bw*.46f);
    if(!ffa&&!ctx.practice) {
        p.text("T  恐怖分子",x+bw*.18f,heroY+UI(19),23,MatchTeamInk(Team::T),.5f,bw*.29f);
        p.text(std::to_string(ctx.scoreT),x+bw*.18f,heroY+UI(52),66,MatchTeamInk(Team::T),.5f);
        p.text("CT  反恐精英",x+bw*.82f,heroY+UI(19),23,MatchTeamInk(Team::CT),.5f,bw*.29f);
        p.text(std::to_string(ctx.scoreCT),x+bw*.82f,heroY+UI(52),66,MatchTeamInk(Team::CT),.5f);
    } else {
        p.text("击杀",x+bw*.18f,heroY+UI(19),23,MatchPanelPainter::muted,.5f);
        p.text(std::to_string(player?player->kills:0),x+bw*.18f,heroY+UI(52),66,MatchPanelPainter::gold,.5f);
        p.text(ffa?"排名":"死亡",x+bw*.82f,heroY+UI(19),23,MatchPanelPainter::muted,.5f);
        p.text(ffa?(rank?"#"+std::to_string(rank):"-"):std::to_string(player?player->deaths:0),x+bw*.82f,heroY+UI(52),66,MatchPanelPainter::gold,.5f);
    }
    p.line(x,heroY+heroH,bw,IM_COL32(155,182,200,68));
    // Highlights are deliberately separate from the underlying table; no invented score.
    const float cardY=heroY+heroH+UI(12),cardH=UI(100),gap=UI(12);
    const float leftW=bw*.38f,rightX=x+leftW+gap,rightW=bw-leftW-gap;
    p.tile(x,cardY,leftW,cardH);
    dl->AddRectFilled(ImVec2(x,cardY+UI(8)),ImVec2(x+UI(3),cardY+cardH-UI(8)),MatchPanelPainter::gold,UI(1));
    p.text("MVP  /  最佳选手",x+UI(16),cardY+UI(10),20,MatchPanelPainter::gold);
    p.text(mvp&&mvp->kills>0?mvp->name:"暂无击杀",x+UI(16),cardY+UI(41),32,
           MatchPanelPainter::bright,0,leftW-UI(125));
    p.text(mvp&&mvp->kills>0?std::to_string(mvp->kills)+" 击杀":"-",x+leftW-UI(16),cardY+UI(55),24,
           MatchPanelPainter::gold,1);
    p.tile(rightX,cardY,rightW,cardH);
    p.text("个人表现",rightX+UI(13),cardY+UI(10),20,MatchPanelPainter::muted);
    const std::string vals[]={std::to_string(player?player->kills:0),std::to_string(player?player->deaths:0),
                              player?RatioText(*player):"-"};
    const char* labels[]={"击杀","死亡","K/D"};
    for(int i=0;i<3;++i){
        const float sx=rightX+rightW*(i+.5f)/3.f;
        p.text(vals[i],sx,cardY+UI(34),34,i==0?MatchPanelPainter::gold:MatchPanelPainter::bright,.5f);
        p.text(labels[i],sx,cardY+UI(72),18,MatchPanelPainter::muted,.5f);
        if(i<2) dl->AddLine(ImVec2(rightX+rightW*(i+1)/3.f,cardY+UI(37)),
                            ImVec2(rightX+rightW*(i+1)/3.f,cardY+UI(83)),IM_COL32(155,180,196,42));
    }
    float ty=cardY+cardH+UI(13);
    if(ffa) DrawMatchRoster(p,all,Team::None,"个人排行榜",x,ty,bw,rowH,true,true,true,mvp);
    else if(split) {
        const float half=(bw-gap)*.5f;
        DrawMatchRoster(p,tRows,Team::T,"恐怖分子  /  T",x,ty,half,rowH,true,false,true,mvp);
        DrawMatchRoster(p,ctRows,Team::CT,"反恐精英  /  CT",x+half+gap,ty,half,rowH,true,false,true,mvp);
    } else {
        ty=DrawMatchRoster(p,tRows,Team::T,"恐怖分子  /  T",x,ty,bw,rowH,true,false,true,mvp);
        DrawMatchRoster(p,ctRows,Team::CT,"反恐精英  /  CT",x,ty+gap,bw,rowH,true,false,true,mvp);
    }
    const float footer=pos.y+h-UI(91), btnH=UI(52), btnW=std::min(UI(235),bw*.26f);
    p.line(x,footer,bw);
    const std::string note=ctx.takeoverKills||ctx.takeoverDeaths
        ?"接管 BOT   "+std::to_string(ctx.takeoverKills)+" 击杀 / "+std::to_string(ctx.takeoverDeaths)+" 死亡"
        :(!ctx.online?"Esc  返回主菜单":ctx.hosting?"返回房间将带全员回大厅  ·  Esc  退出并关闭房间":"返回房间将带全员回大厅  ·  Esc  退出房间");
    p.text(note,x+UI(2),footer+UI(31),18,MatchPanelPainter::muted,0,bw-2*btnW-UI(30));
    ImFont* btnFont=imGuiUI_?imGuiUI_->GetFont(23):nullptr;
    if(btnFont) ImGui::PushFont(btnFont);
    ImGui::SetCursorScreenPos(ImVec2(x+bw-2*btnW-gap,footer+UI(18)));
    if(Controls::Button(imGuiUI_,ctx.online?"退出房间":"返回主菜单",ImVec2(btnW,btnH),Controls::Finish::Steel)) {
        if(actions.playClick) actions.playClick();
        if(actions.goState) actions.goState(MAIN_MENU);
    }
    ImGui::SetCursorScreenPos(ImVec2(x+bw-btnW,footer+UI(18)));
    if(Controls::Button(imGuiUI_,ctx.online?"返回房间":"再来一局",ImVec2(btnW,btnH),Controls::Finish::Champagne)) {
        if(actions.playClick) actions.playClick();
        if(ctx.online) {if(actions.returnToLobby)actions.returnToLobby();}
        else if(actions.startMatch) actions.startMatch();
    }
    if(btnFont) ImGui::PopFont();
    ImGui::End();
    ImGui::PopStyleVar(3);
}

