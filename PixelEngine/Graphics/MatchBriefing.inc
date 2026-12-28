// Render the same briefing during the card transition, real loading milestones
// and the final crossfade. Coordinates on the tactical inset are north-up.
void GameUI::DrawLoadingOverlay(const LoadingCtx& ctx) {
    const auto* vp = ImGui::GetMainViewport();
    const ImVec2 o = vp->Pos;
    const float w=vp->Size.x, h=vp->Size.y, s=std::min(w/1640.f,h/1000.f);
    if (s<=0) return;
    auto* dl=ImGui::GetForegroundDrawList();
    const auto at=[&](float x,float y){ return ImVec2(o.x+x,o.y+y); };
    const auto ink=[&](int r,int g,int b,int a=255) { return IM_COL32(r,g,b,int(a*ctx.opacity)); };
    const auto gold=ink(255,194,96), white=ink(246,248,243), ice=ink(157,193,206);
    auto text=[&](float x,float y,float size,ImU32 color,const char* str,float pivot=0.f) {
        ImFont* f=size>=80 && imGuiUI_->mapTitleFont ? imGuiUI_->mapTitleFont : imGuiUI_->GetFont(int(size));
        if (!f) f=ImGui::GetFont();
        const float px=std::round(size*s);
        float offset=pivot ? f->CalcTextSizeA(px,FLT_MAX,0,str).x*pivot : 0.f;
        dl->AddText(f,px,at(std::round(x-offset),std::round(y)),color,str);
    };
    const float t=ctx.reduceMotion ? 1.6f : ctx.seconds;
    const float enter=MatchLoading::Ease((t-.26f)/.8f);
    const float margin=w*.065f, floor=h*.89f;
    const auto tex=reinterpret_cast<ImTextureID>(ctx.preview);
    int tw=0,th=0;
    if (ctx.preview) SDL_QueryTexture(static_cast<SDL_Texture*>(ctx.preview),nullptr,nullptr,&tw,&th);
    dl->AddRectFilled(o,at(w,h),ink(8,17,25));
    if (tw>0 && th>0) {
        float cover=std::max(w/tw,h/th)*(1.18f+.07f*std::cos(t*.35f));
        const float dx=(w-tw*cover)*.5f,dy=(h-th*cover)*.5f+.032f*h*std::sin(t*.34f);
        dl->AddImage(tex,at(dx,dy),at(dx+tw*cover,dy+th*cover),{0,0},{1,1},ink(108,147,164,155));
    }
    const auto left=ink(4,12,22,242), right=ink(10,27,39,90);
    dl->AddRectFilledMultiColor(o,at(w,h),left,right,right,left);
    const auto edge=ink(2,9,16,240),clear=ink(3,10,18,0);
    dl->AddRectFilledMultiColor(at(0,h*.52f),at(w,h),clear,clear,edge,edge);
    for (float x=margin;x<w;x+=88*s) dl->AddLine(at(x,0),at(x,h),ink(170,213,232,12));
    for (float y=floor;y>0;y-=88*s) dl->AddLine(at(0,y),at(w,y),ink(170,213,232,12));

    constexpr float pi=3.14159265f;
    const float cx=w*.715f, cy=h*.455f, r=std::min(.195f*w,.335f*h)*(.94f+.06f*enter);
    auto polar=[&](float a,float d){return at(cx+d*std::cos(a),cy+d*std::sin(a));};
    dl->AddCircleFilled(at(cx,cy),r*1.05f,ink(4,14,23,167),128);
    dl->AddCircle(at(cx,cy),r*1.11f,ink(186,211,220,66),160);
    for(int i=0;i<120;++i) {
        const float a=pi*i/60.f;
        dl->AddLine(polar(a,r*1.035f),polar(a,r*(i%10==0?1.092f:1.056f)),
                    i%10==0?gold:ink(196,223,232,110),std::max(1.f,s*1.5f));
    }
    text(cx,cy-r*1.11f-29*s,18,gold,"N",.5f);
    const float fit=tw>0 && th>0 ? 1.52f*r/std::max(tw,th) : 0.f;
    const float mw=tw*fit,mh=th*fit;
    const float mx=cx-mw*.5f,my=cy-mh*.5f;
    if (fit>0) {
        dl->AddImage(tex,at(mx,my),at(mx+mw,my+mh),{0,0},{1,1},ink(205,223,224,248));
        dl->AddRect(at(mx,my),at(mx+mw,my+mh),ink(204,225,230,138));
        for(int a : {0,1}) for(int b : {0,1}) {
            float x=mx+a*mw,y=my+b*mh;
            dl->AddLine(at(x,y),at(x+(1-2*a)*22*s,y),gold,2*s);
            dl->AddLine(at(x,y),at(x,y+(1-2*b)*22*s),gold,2*s);
        }
    }
    for (int i=1;i<=3;++i) dl->AddCircle(at(cx,cy),r*i/3.f,ink(176,228,238,58),128);
    const float sweep=t*1.78f-2.15f;
    const auto drawFlags=dl->Flags;
    dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    for(int i=0;i<30;++i) {
        float a=sweep-i*.026f;
        dl->AddTriangleFilled(at(cx,cy),polar(a,r),polar(a-.027f,r),ink(255,201,105,66-2*i));
    }
    dl->Flags=drawFlags;
    dl->AddLine(at(cx,cy),polar(sweep,r),ink(255,210,128,198),1.8f*s);
    dl->AddCircleFilled(at(cx,cy),4*s,gold);
    if(ctx.world && fit>0 && ctx.world->GetMapPixelW()>0 && ctx.world->GetMapPixelH()>0) {
        for(const auto& site:ctx.world->GetBombSites()) {
            const float x=mx+mw*site.cx/ctx.world->GetMapPixelW();
            const float y=my+mh*site.cy/ctx.world->GetMapPixelH();
            float pulse=std::fmod(t,1.f);
            dl->AddCircle(at(x,y),(23+24*pulse)*s,ink(255,202,100,int(220*(1-pulse))),40,2*s);
            dl->AddCircleFilled(at(x,y),21*s,ink(14,22,29),40);
            dl->AddCircle(at(x,y),21*s,gold,40,2*s);
            text(x,y-13*s,25,gold,site.name.c_str(),.5f);
        }
    }
    const int done=MatchLoading::Completed(ctx.step);
    if(done) {
        dl->PathArcTo(at(cx,cy),r*1.11f,-pi*.5f,pi*(2.f*done/MatchLoading::Total-.5f),144);
        dl->PathStroke(gold,0,3*s);
    }
    char label[96];
    text(margin,h*.08f,20,ice,"CS2D     /     FIELD BRIEFING");
    text(w-margin,h*.08f,19,ice,"TACTICAL  VIEW     +",1.f);
    float x=margin-26*s*(1-enter);
    dl->AddRectFilled(at(x,h*.305f),at(x+5*s,h*.305f+25*s),gold);
    text(x+18*s,h*.305f,23,gold,ctx.mode);
    text(x,h*.357f,92,white,ctx.map?ctx.map->name:"战场");
    std::string code=ctx.map?ctx.map->id:"custom";
    for(char& ch:code) {
        if(ch=='_') ch=' ';
        else if(ch>='a' && ch<='z') ch=char(ch-'a'+'A');
    }
    text(x+3*s,h*.357f+113*s,25,ice,code.c_str());
    static constexpr const char* tips[]={
        "静步不会发出脚步声。快到拐角时，放慢一点。",
        "脚步越来越闷？对方可能绕到了墙后。",
        "过拐角前，先把准星放在对方可能露头的位置。",
        "弹匣还有子弹。先找掩体，再考虑换弹。",
        "烟雾能挡住视线，挡不住子弹。",
        "脚步在屏幕左边响，转身后它依然在左边。",
        "小鸡没有报点义务。它们甚至没领工资。",
        "枪法随缘，掩体要选好。",
        "脚步偏亮时看屏幕上方，偏沉时留意下方。",
        "别在同一个拐角探头三次。对面可能已经摆好椅子了。"
    };
    const int tip=(ctx.tip+int(ctx.seconds/6))%int(std::size(tips));
    std::snprintf(label,sizeof(label),"FIELD NOTE    /    %02d",tip+1);
    text(margin,h*.655f,17,gold,label);
    text(margin,h*.655f+36*s,25,white,tips[tip]);
    text(margin,floor-45*s,21,white,MatchLoading::Label(ctx.step));
    std::snprintf(label,sizeof(label),"%02d   /   %02d",done,MatchLoading::Total);
    text(w-margin,floor-45*s,21,gold,label,1.f);
    const float segment=(w-2*margin+7*s)/MatchLoading::Total;
    for(int i=0;i<MatchLoading::Total;++i) {
        float start=margin+segment*i, end=start+segment-7*s;
        dl->AddRectFilled(at(start,floor),at(end,floor+5*s),i<done?gold:ink(157,193,206,76));
        if(i==done) {
            float scan=(end-start)*.68f*(.5f-.5f*std::cos(t*5.f));
            dl->AddRectFilled(at(start+scan,floor),at(start+scan+(end-start)*.32f,floor+5*s),white);
        }
    }
}
