#pragma once
#include "Menu3DModel.hpp"
#include "SkinPaint.hpp"
#include <SDL_opengl.h>

namespace Skin {
// GLB stores the authored Z-up display in glTF Y-up coordinates.
class Board {
    SDL_Window* win=nullptr;
    SDL_GLContext gl=nullptr;
    std::unique_ptr<Menu3DModel> model;
    int index=-1;
    GLuint decal=0;
    SDL_Texture* output=nullptr;
    static constexpr int width=960,height=480;
    struct Restore {
        SDL_Window* old=SDL_GL_GetCurrentWindow();
        SDL_GLContext ctx=SDL_GL_GetCurrentContext();
        ~Restore(){SDL_GL_MakeCurrent(old,ctx);}
    };
public:
    ~Board(){
        Restore restore;
        if(gl){
            SDL_GL_MakeCurrent(win,gl);
            model.reset();
            glDeleteTextures(1,&decal);
            SDL_GL_DeleteContext(gl);
        }
        if(win)SDL_DestroyWindow(win);
        if(output)SDL_DestroyTexture(output);
    }
    static int master(int knife) {
        // display-manifest.json in KnifeCatalog order
        constexpr int selection[]={0,0,1,0,0,1,2,2,2,0,2,1,2,2,0,2,0,0,2,0,2};
        static_assert(std::size(selection)==Knives::count);
        return selection[Knives::Validated(knife)];
    }
    SDL_Texture* render(SDL_Renderer* renderer,int which, SDL_Surface* hud,float yaw,float pitch,bool changed){
        if(!hud)return nullptr;
        if(output && !changed && index==which)return output;
        std::vector<Byte> pixels(width*height*4);
        {
            Restore restore;
            if(!win){
                SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,2);
                SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,1);
                SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE,24);
                SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE,8);
                win=SDL_CreateWindow("Studio",0,0,width,height,SDL_WINDOW_OPENGL|SDL_WINDOW_HIDDEN);
                if(win)gl=SDL_GL_CreateContext(win);
            }
            if(!gl || SDL_GL_MakeCurrent(win,gl)!=0)return nullptr;
            if(which!=index){
                model=std::make_unique<Menu3DModel>();
                const char* names[]={"slate","olive","bronze"};
                index=-1;
                if(!model->Load(std::string("assets/models/studio/")+names[which]+".glb"))return nullptr;
                model->Update(0);index=which;
            }
            glViewport(0,0,width,height);
            glClearColor(.061f,.083f,.114f,1);
            glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
            glEnable(GL_DEPTH_TEST);glEnable(GL_NORMALIZE);
            glMatrixMode(GL_PROJECTION);glLoadIdentity();glOrtho(-.58,.58,-.29,.29,-2,2);
            glMatrixMode(GL_MODELVIEW);glLoadIdentity();
            glEnable(GL_LIGHTING);glEnable(GL_LIGHT0);glEnable(GL_COLOR_MATERIAL);
            GLfloat position[]={-.4f,.8f,1,0}, ambient[]={.53f,.53f,.55f,1};
            glLightfv(GL_LIGHT0,GL_POSITION,position);
            glLightModelfv(GL_LIGHT_MODEL_AMBIENT,ambient);
            glRotatef(pitch,1,0,0);glRotatef(yaw,0,1,0);
            glPushMatrix();glRotatef(90,1,0,0);
            model->DrawRaw();
            glPopMatrix();
            glDisable(GL_LIGHTING);glDisable(GL_CULL_FACE);
            glEnable(GL_TEXTURE_2D);glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
            if(!decal)glGenTextures(1,&decal);
            glBindTexture(GL_TEXTURE_2D,decal);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,hud->w,hud->h,0,GL_RGBA,GL_UNSIGNED_BYTE,hud->pixels);
            float scale=std::min(.78f/hud->w,.45f*.57f/hud->h);
            float w=scale*hud->w*.5f,h=scale*hud->h*.5f;
            glColor4f(1,1,1,1);
            glBegin(GL_QUADS);
            glTexCoord2f(0,0);glVertex3f(-w,h,.062f);
            glTexCoord2f(1,0);glVertex3f(w,h,.062f);
            glTexCoord2f(1,1);glVertex3f(w,-h,.062f);
            glTexCoord2f(0,1);glVertex3f(-w,-h,.062f);
            glEnd();
            glDisable(GL_TEXTURE_2D);glDisable(GL_BLEND);
            glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        }
        if(!output)output=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STREAMING,width,height);
        if(output){SDL_UpdateTexture(output,nullptr,pixels.data(),width*4);SDL_SetTextureScaleMode(output,SDL_ScaleModeLinear);}
        return output;
    }
};
}
