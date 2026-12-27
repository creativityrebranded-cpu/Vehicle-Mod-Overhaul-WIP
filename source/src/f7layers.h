#pragma once
// Three-layer F7 editing (2026-11-03, notes/route-fields-20261103/F7_THREE_LAYER_SPEC.md): pure helpers shared by
// the editor and its headless layout test. The stroke font has no middle dot, en dash or arrow: " - " and "->" stand in.
#include "roadplan.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace f7layers {
enum Group { Field=0, Flow=1, Position=2, Rules=3 };
inline const char* GroupName(int g) {constexpr const char* n[]{"Field","Flow","Position","Rules"};return n[std::clamp(g,0,3)];}
inline const char* ShortKind(int kind) {constexpr const char* n[]{"Default","Flat","Box","Round","Tube","Trap","Open"};return kind>=0&&kind<=6?n[kind]:"?";}
inline const char* LinkName(int connector) {return connector==1?"Bend":connector==3?"Taper":"Sharp";}
// Pixels per letter of editor text: strokefont::kAdvance (Future face, 6.0) x the editor's kUnit (1.5). One value for every
// fit and cut (2026-11-11; it was the literal 8.25 of the Classic face in 30 places). routeedit.cpp asserts it matches.
inline constexpr double kLetterPx = 9.0;
// Cut to `width` px at `advance` px a letter; a cut line ends in "...".
inline std::string Fit(const std::string& s,double width,double advance) {
    const int fit=int(width/std::max(1e-9,advance));
    if(int(s.size())<=fit)return s;
    if(fit<=3)return s.substr(0,std::size_t(std::max(0,fit)));
    return s.substr(0,std::size_t(fit-3))+"...";
}
// Cross-section outline for the dock preview in (s, h): s across -1..1, h up from the floor, roof at heightRatio.
inline std::vector<std::pair<double,double>> Outline(const roadplan::Primitive& k,double heightRatio) {
    constexpr double kPi=3.141592653589793;
    std::vector<std::pair<double,double>> o;const double H=std::max(.05,heightRatio);
    switch(k.kind){
    case roadplan::Flat:o={{-1,0},{1,0},{1,.04},{-1,.04}};break;
    case roadplan::Tube:for(int i=0;i<=16;++i){const double a=kPi*i/16;o.push_back({std::cos(a),H*std::sin(a)});}break;
    case roadplan::Trapezoid:{const double t=std::clamp(k.param,.1,1.0);o={{-1,0},{1,0},{t,H},{-t,H}};break;}
    case roadplan::Rounded:{const double r=std::clamp(k.param/8.0,0.05,std::min(1.0,H));o={{-1,0},{1,0}};
        for(int i=0;i<=6;++i){const double a=kPi/2*i/6;o.push_back({1-r+r*std::cos(a),H-r+r*std::sin(a)});}
        for(int i=0;i<=6;++i){const double a=kPi/2+kPi/2*i/6;o.push_back({-1+r+r*std::cos(a),H-r+r*std::sin(a)});}break;}
    default:o={{-1,0},{1,0},{1,H},{-1,H}};break;
    }
    return o;
}
// A cross-section point at `depth` along the road, turned by `turn` about the vertical, seen slightly from above.
inline std::pair<double,double> Project(double s,double h,double depth,double turn,double cx,double cy,double scale) {
    const double x=s*std::cos(turn)+depth*std::sin(turn),z=-s*std::sin(turn)+depth*std::cos(turn);
    return {cx+x*scale,cy-h*scale+z*scale*.35};
}
// ---- 2026-12-27 design match: outlines shared by the game and the UI preview ----
using Outline2 = std::vector<std::pair<double,double>>;
// A four-cornered box (clockwise) with rounded corners, as points.
inline Outline2 RoundQuad(const Outline2& q,double r,int steps=5) {
    Outline2 o;const std::size_t n=q.size();
    for(std::size_t i=0;i<n;++i){
        const auto c=q[i],a=q[(i+n-1)%n],b=q[(i+1)%n];
        const double la=std::hypot(a.first-c.first,a.second-c.second),lb=std::hypot(b.first-c.first,b.second-c.second);
        const double ta=std::min(r,la/2)/std::max(la,1e-9),tb=std::min(r,lb/2)/std::max(lb,1e-9);
        const std::pair<double,double> p0{c.first+(a.first-c.first)*ta,c.second+(a.second-c.second)*ta},p1{c.first+(b.first-c.first)*tb,c.second+(b.second-c.second)*tb};
        for(int k=0;k<=steps;++k){const double t=double(k)/steps,u=1-t;o.push_back({u*u*p0.first+2*u*t*c.first+t*t*p1.first,u*u*p0.second+2*u*t*c.second+t*t*p1.second});}
    }
    return o;
}
// The Help box: the mock-up's mild tilt (the right end rises and is a little taller) with rounded corners.
inline Outline2 HelpOutline(double x,double y,double w,double h,double s) {
    return RoundQuad({{x,y+1*s},{x+w,y-2*s},{x+w,y+h},{x,y+h+1*s}},12*s);
}
// Ellipse from angle a0 to a1 (radians, y down): the soft shades behind the top tools and along the bottom edge.
inline Outline2 Ellipse(double cx,double cy,double rx,double ry,double a0,double a1,int steps=40) {
    Outline2 o;for(int i=0;i<=steps;++i){const double a=a0+(a1-a0)*i/steps;o.push_back({cx+rx*std::cos(a),cy+ry*std::sin(a)});}return o;
}
// A route's file name as words for the screen ("lc_sky_north_south" -> "Sky north south"); the id itself never changes.
inline std::string PlainName(const std::string& id) {
    std::string s=id;
    if(s.size()>3&&(s[0]=='l'||s[0]=='L')&&(s[1]=='c'||s[1]=='C')&&s[2]=='_')s.erase(0,3);
    for(char& c:s){if(c=='_')c=' ';else if(c>='A'&&c<='Z')c=char(c-'A'+'a');}
    if(!s.empty()&&s[0]>='a'&&s[0]<='z')s[0]=char(s[0]-'a'+'A');
    return s.empty()?id:s;
}
}
