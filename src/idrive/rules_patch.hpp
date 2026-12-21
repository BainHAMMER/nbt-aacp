// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Valentin Radu
//
// rules_patch.hpp - two more rules for iDrive's plugin pages, made at run time out of the car's own rules file.
// iDrive picks a plugin component's widget by the rules in /opt/hmi/data/ro/app/hmigenengine/hmigen_generationrules.pbg
// (protobuf: one message, field 1, of rules, field 1 each; a rule: 3 = the component with its widget (5: 1 name,
// 5 sizes, then widget properties: 11 an int, 16 a float), 4 = the XML tag, 8 = the model's modelType). Ours, for a
// <list> whose raListModel has that modelType:
//   "Language": drawn as Settings > Time/date draws "Time zone" (the widget lista1_language2d: a text, and its value
//     in a box at the right), which no rule gives a plugin. The car's rule for a list with modelType
//     "HeaderAndDetail", with the widget's name changed, the sizes' column properties (fields other than 1, 3 .. 6)
//     left out and the widget property 2514 = 32 (as on the Time/date page) added.
//   "Tick": a row with a tick at its left as iDrive's checkbox rows have it (column 1 a picture of iDrive's own
//     checkbox, column 2 the text). The car's plain list rule (no modelType) with two widget properties added:
//     LeftMarginWidth 2088 = 2 (the row starts where a checkbox row does) and Column1Y 861 = 0.70 (the picture at the
//     text's height).
// Both go right after the HeaderAndDetail rule, every other byte of the file as it was. Emulator 2026-12-21 (the
// same rules in the same place, made by hand then): the rows drew that way; without them the same lists draw as plain
// columns (the tick 14 px right and 8 px low). No STL (the plugin is built without exceptions).
// Pure, host-tested (test_rules_patch_host.cpp).
#ifndef NBT_RULES_PATCH_HPP
#define NBT_RULES_PATCH_HPP

#include <stdlib.h>
#include <string.h>

namespace rulespatch {

const char* const kBoxedHint="Language";            // the raListModel's modelType in NbtAndroidAuto.xml
const char* const kBoxedWidget="lista1_language2d";
const char* const kBaseHint="HeaderAndDetail";
const unsigned kBoxProperty=2514, kBoxValue=32;
const char* const kTickHint="Tick";
const unsigned kTickMargin=2088, kTickMarginValue=2, kTickY=861;
const unsigned char kTickYValue[4]={0x33,0x33,0x33,0x3f};   // 0.70f, little-endian

struct Buf { unsigned char* d; size_t n, cap; bool bad; };
inline void bufInit(Buf& b) { b.d=0;b.n=b.cap=0;b.bad=false; }
inline void bufFree(Buf& b) { free(b.d);bufInit(b); }
inline void put(Buf& b,const void* p,size_t n) {
    if(b.bad)return;
    if(b.n+n>b.cap){
        size_t c=b.cap?b.cap*2:256;
        while(c<b.n+n)c*=2;
        unsigned char* d=(unsigned char*)realloc(b.d,c);
        if(!d){b.bad=true;return;}
        b.d=d;b.cap=c;
    }
    if(n)memcpy(b.d+b.n,p,n);
    b.n+=n;
}
inline void putVarint(Buf& b,unsigned long long v) {
    unsigned char t[10];int n=0;
    do{const unsigned char c=(unsigned char)(v&0x7f);v>>=7;t[n++]=(unsigned char)(c|(v?0x80:0));}while(v);
    put(b,t,(size_t)n);
}
inline void putBytes(Buf& b,unsigned field,const void* p,size_t n) { putVarint(b,(unsigned long long)field<<3|2);putVarint(b,n);put(b,p,n); }
inline void putNum(Buf& b,unsigned field,unsigned long long v) { putVarint(b,(unsigned long long)field<<3);putVarint(b,v); }

// one field of a message: raw = its bytes with the key; data / len of a length-delimited one
struct Field { unsigned field, wire; const unsigned char* data; size_t len; const unsigned char* raw; size_t rawLen; };
inline bool varint(const unsigned char*& p,const unsigned char* end,unsigned long long& v) {
    v=0;
    for(int s=0;s<64&&p<end;s+=7){const unsigned char c=*p++;v|=(unsigned long long)(c&0x7f)<<s;if(c<0x80)return true;}
    return false;
}
inline bool next(const unsigned char*& p,const unsigned char* end,Field& f) {
    unsigned long long k,n;
    f.raw=p;f.data=0;f.len=0;
    if(!varint(p,end,k))return false;
    f.field=(unsigned)(k>>3);f.wire=(unsigned)(k&7);
    if(!f.field)return false;
    if(f.wire==0){if(!varint(p,end,n))return false;}
    else if(f.wire==2){if(!varint(p,end,n)||n>(unsigned long long)(end-p))return false;f.data=p;f.len=(size_t)n;p+=n;}
    else if(f.wire==5){if(end-p<4)return false;p+=4;}
    else if(f.wire==1){if(end-p<8)return false;p+=8;}
    else return false;
    f.rawLen=(size_t)(p-f.raw);
    return true;
}
inline bool is(const Field& f,unsigned field,const char* text) { return f.field==field&&f.wire==2&&f.len==strlen(text)&&!memcmp(f.data,text,f.len); }

// a size of the widget: only its name and box (1, 3 .. 6)
inline bool size(const unsigned char* p,size_t n,Buf& out) {
    const unsigned char* end=p+n;Field f;
    while(p<end){
        if(!next(p,end,f))return false;
        if(f.field==1||(f.field>=3&&f.field<=6))put(out,f.raw,f.rawLen);
    }
    return true;
}
inline bool sizes(const unsigned char* p,size_t n,Buf& out) {
    const unsigned char* end=p+n;Field f;
    while(p<end){
        if(!next(p,end,f))return false;
        if(f.field!=2||f.wire!=2){put(out,f.raw,f.rawLen);continue;}
        Buf s;bufInit(s);
        const bool ok=size(f.data,f.len,s);
        putBytes(out,2,s.d,s.n);
        const bool bad=s.bad;bufFree(s);
        if(!ok||bad)return false;
    }
    return true;
}
// the widget: its name ours (exactly one), its sizes without their properties, then the box property
inline bool widget(const unsigned char* p,size_t n,Buf& out) {
    const unsigned char* end=p+n;Field f;int names=0;
    while(p<end){
        if(!next(p,end,f))return false;
        if(f.field==1&&f.wire==2){putBytes(out,1,kBoxedWidget,strlen(kBoxedWidget));++names;}
        else if(f.field==5&&f.wire==2){
            Buf s;bufInit(s);
            const bool ok=sizes(f.data,f.len,s);
            putBytes(out,5,s.d,s.n);
            const bool bad=s.bad;bufFree(s);
            if(!ok||bad)return false;
        }else put(out,f.raw,f.rawLen);
    }
    Buf prop;bufInit(prop);
    putNum(prop,1,kBoxProperty);putNum(prop,2,kBoxValue);
    putBytes(out,11,prop.d,prop.n);
    const bool bad=prop.bad;bufFree(prop);
    return names==1&&!bad;
}
// the plain list's widget as it is, then the two properties of a ticked row
inline bool tickWidget(const unsigned char* p,size_t n,Buf& out) {
    const unsigned char* end=p+n;Field f;int names=0;
    while(p<end){
        if(!next(p,end,f))return false;
        if(f.field==1&&f.wire==2)++names;
    }
    put(out,end-n,n);
    Buf prop;bufInit(prop);
    putNum(prop,1,kTickMargin);putNum(prop,2,kTickMarginValue);
    putBytes(out,11,prop.d,prop.n);
    prop.n=0;
    putNum(prop,1,kTickY);putVarint(prop,2u<<3|5);put(prop,kTickYValue,4);
    putBytes(out,16,prop.d,prop.n);
    const bool bad=prop.bad;bufFree(prop);
    return names==1&&!bad;
}
inline bool component(const unsigned char* p,size_t n,Buf& out,bool tick) {
    const unsigned char* end=p+n;Field f;int widgets=0;
    while(p<end){
        if(!next(p,end,f))return false;
        if(f.field!=5||f.wire!=2){put(out,f.raw,f.rawLen);continue;}
        Buf w;bufInit(w);
        const bool ok=tick?tickWidget(f.data,f.len,w):widget(f.data,f.len,w);
        putBytes(out,5,w.d,w.n);
        const bool bad=w.bad;bufFree(w);
        if(!ok||bad)return false;
        ++widgets;
    }
    return widgets==1;
}
// a rule's tag is "list" and its modelType is hint
inline bool listRule(const unsigned char* p,size_t n,const char* hint,bool* understood) {
    const unsigned char* end=p+n;Field f;bool list=false,hinted=false;
    while(p<end){
        if(!next(p,end,f)){*understood=false;return false;}
        if(is(f,4,"list"))list=true;
        if(is(f,8,hint))hinted=true;
    }
    return list&&hinted;
}

// one of ours out of the car's rule: its component's widget changed, hint as its modelType; as an entry of the rules
inline bool derive(const Field& from,const char* hint,bool tick,Buf& entry) {
    Buf ours;bufInit(ours);
    const unsigned char* r=from.data;const unsigned char* const re=r+from.len;
    Field f;int components=0,hints=0;bool ok=true;
    while(ok&&r<re){
        if(!next(r,re,f)){ok=false;break;}
        if(f.field==3&&f.wire==2){
            Buf c;bufInit(c);
            ok=component(f.data,f.len,c,tick)&&!c.bad;
            putBytes(ours,3,c.d,c.n);
            bufFree(c);
            ++components;
        }else if(f.field==8&&f.wire==2){putBytes(ours,8,hint,strlen(hint));++hints;}
        else put(ours,f.raw,f.rawLen);
    }
    ok=ok&&components==1&&hints==1&&!ours.bad;
    if(ok)putBytes(entry,1,ours.d,ours.n);
    bufFree(ours);
    return ok&&!entry.bad;
}

enum Result { kPatched, kAlready, kNotUnderstood };
// in: the rules file. kPatched: out = the file with our two rules after the HeaderAndDetail one. kAlready: it has
// them (ours, read back through the link). kNotUnderstood: not the file this was written for, out is not to be used.
inline Result patch(const unsigned char* in,size_t n,Buf& out) {
    const unsigned char* p=in;const unsigned char* const end=in+n;
    Field top;
    if(!n||!next(p,end,top)||top.field!=1||top.wire!=2||p!=end)return kNotUnderstood;
    const unsigned char* q=top.data;const unsigned char* const qe=q+top.len;
    Field rule,base,plain;bool haveBase=false,havePlain=false,boxed=false,ticked=false,understood=true;
    while(q<qe){
        if(!next(q,qe,rule)||rule.field!=1||rule.wire!=2)return kNotUnderstood;
        if(listRule(rule.data,rule.len,kBoxedHint,&understood))boxed=true;
        if(listRule(rule.data,rule.len,kTickHint,&understood))ticked=true;
        if(!haveBase&&listRule(rule.data,rule.len,kBaseHint,&understood)){base=rule;haveBase=true;}
        if(!havePlain&&listRule(rule.data,rule.len,"",&understood)){plain=rule;havePlain=true;}
        if(!understood)return kNotUnderstood;
    }
    if(boxed&&ticked)return kAlready;
    if(boxed||ticked||!haveBase||!havePlain)return kNotUnderstood;
    Buf entries;bufInit(entries);
    bool ok=derive(base,kBoxedHint,false,entries)&&derive(plain,kTickHint,true,entries);
    if(ok){
        const unsigned char* const after=base.raw+base.rawLen;
        putVarint(out,1u<<3|2);putVarint(out,top.len+entries.n);
        put(out,top.data,(size_t)(after-top.data));put(out,entries.d,entries.n);put(out,after,(size_t)(qe-after));
        ok=!out.bad;
    }
    bufFree(entries);
    return ok?kPatched:kNotUnderstood;
}

}   // namespace rulespatch
#endif
