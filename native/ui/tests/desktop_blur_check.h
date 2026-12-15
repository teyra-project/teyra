#include <math.h>
// Independent scalar check for the cropped backdrop operation on SDL3.
static int check_blur(SDL_Renderer *renderer, double scale, double x, double y, double w, double h, int radius) {
    SDL_Surface *before = SDL_RenderReadPixels(renderer, NULL);
    CHECK(before);
    CHECK(ui_backdrop_blur(x,y,w,h,radius));
    SDL_Surface *after = SDL_RenderReadPixels(renderer,NULL);
    CHECK(after);
    CHECK(before->w == after->w && before->h == after->h);
    int x0=(int)(x*scale), y0=(int)(y*scale), x1=(int)ceil((x+w)*scale), y1=(int)ceil((y+h)*scale);
    if(x0 < 0)x0=0;
    if(y0 < 0)y0=0;
    if(x1 > before->w)x1=before->w;
    if(y1 > before->h)y1=before->h;
    int width=x1-x0, height=y1-y0;
    CHECK(width>0 && height>0);
    unsigned char *hpass=calloc((size_t)width*height,4);
    CHECK(hpass);
    for(int row=0;row<height;row++)for(int col=0;col<width;col++) {
        int sum[4]={0},count=0;
        for(int i=col-radius;i<=col+radius;i++) {
            if(i<0 || i>=width)continue;
            Uint8 c[4];
            CHECK(SDL_ReadSurfacePixel(before,x0+i,y0+row,c,c+1,c+2,c+3));
            for(int k=0;k<4;k++)sum[k]+=c[k];
            count++;
        }
        for(int k=0;k<4;k++)hpass[4*(row*width+col)+k]=(unsigned char)((sum[k]+count/2)/count);
    }
    for(int row=-1;row<=height;row++)for(int col=-1;col<=width;col++) {
        if(x0+col < 0 || x0+col>=before->w || y0+row<0 || y0+row>=before->h)continue;
        Uint8 c[4],expected[4];
        CHECK(SDL_ReadSurfacePixel(after,x0+col,y0+row,c,c+1,c+2,c+3));
        if(row<0||row>=height||col<0||col>=width) {
            CHECK(SDL_ReadSurfacePixel(before,x0+col,y0+row,expected,expected+1,expected+2,expected+3));
        } else {
            int sum[4]={0},count=0;
            for(int j=row-radius;j<=row+radius;j++) {
                if(j<0||j>=height)continue;
                for(int k=0;k<4;k++)sum[k]+=hpass[4*(j*width+col)+k];
                count++;
            }
            for(int k=0;k<4;k++)expected[k]=(Uint8)((sum[k]+count/2)/count);
        }
        for(int k=0;k<4;k++) {
            if(abs((int)c[k]-expected[k])>1) {
                fprintf(stderr,"Mismatch at (%d,%d) channel %d: %d expected, got %d\n",col+x0,row+y0,k,expected[k],c[k]);
                free(hpass);
                SDL_DestroySurface(before);
                SDL_DestroySurface(after);
                return -1;
            }
        }
    }
    free(hpass);
    SDL_DestroySurface(before);
    SDL_DestroySurface(after);
    return 0;
}
static int check_box_filter(SDL_Renderer *renderer, double scale) {
    const double colors[] = {0.1,0.3,0.9,0.67, 0.95,0.5,0.03,0.25};
    const double stops[] = {0,1};
    CHECK(vr_ui_linear_gradient(12,17,80,61,5,colors,stops,2,0,0,1,0));
    CHECK(check_blur(renderer,scale,15,21,73,53,6)==0);
    CHECK(check_blur(renderer,scale,6.25,33.5,29.5,23,3)==0);
    CHECK(check_blur(renderer,scale,-10,-20,55,61,10)==0);
    CHECK(check_blur(renderer,scale,11,17,1,1,64)==0);
    CHECK(check_blur(renderer,scale,11,17,60,4,0)==0);
    CHECK(ui_backdrop_blur(-110,-111,5,6,3));
    CHECK(ui_backdrop_blur(10,10,0,7,3));
    CHECK(!ui_backdrop_blur(10,10,-1,7,0));
    CHECK(!ui_backdrop_blur(10,10,7,7,65));
    CHECK(vr_ui_clip_push(100,200,60,40));
    CHECK(vr_ui_clip_push(110,210,20,20));
    CHECK(ui_backdrop_blur(110,210,20,20,6));
    CHECK(vr_ui_rect(80,180,100,100,0,0xffaabbcc));
    CHECK(vr_ui_clip_pop());
    CHECK(vr_ui_rect(77,180,30,100,0,0xff224466));
    CHECK(vr_ui_clip_pop());
    SDL_Surface *s=SDL_RenderReadPixels(renderer,NULL);
    CHECK(s);
    CHECK(pixel(s,scale,114,215,170,187,204));
    CHECK(pixel(s,scale,103,226,34,68,102));
    Uint8 c[4];
    CHECK(SDL_ReadSurfacePixel(s,(int)(90*scale),(int)(215*scale),c,c+1,c+2,c+3));
    CHECK(c[0]!=34 || c[1]!=68 || c[2]!=102);
    CHECK(SDL_ReadSurfacePixel(s,(int)(140*scale),(int)(215*scale),c,c+1,c+2,c+3));
    CHECK(c[0]!=170 || c[1]!=187 || c[2]!=204);
    SDL_DestroySurface(s);
    return 0;
}
