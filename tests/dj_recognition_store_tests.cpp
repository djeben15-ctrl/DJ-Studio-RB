#include "DJRecognitionStore.h"
#include <cassert>
#include <cstdio>
#include <iostream>
int main(){
    using namespace rbsmart::recognition;
    Store db(":memory:");assert(db.ok());
    assert(db.put("/test/a.mp3","r1",{{123,2},{456,12}}));
    auto id=db.idFor("/test/a.mp3","r1");assert(id>0&&db.idFor("/test/a.mp3","bad")==0);
    assert(db.lookup(123,{id}).size()==1&&db.lookup(123,{}).empty());
    assert(db.put("/test/a.mp3","r2",{{777,44}}));
    assert(db.idFor("/test/a.mp3","r1")==0&&db.idFor("/test/a.mp3","r2")==id);
    assert(db.lookup(123,{id}).empty()&&db.lookup(777,{id}).size()==1);
    std::vector<Mark> common;for(int i=0;i<101;++i)common.push_back({111,i});
    assert(db.put("/test/b.mp3","r1",common));
    auto id2=db.idFor("/test/b.mp3","r1");assert(db.lookup(111,{id2}).empty());
    std::cout<<"Local SQLite index: revision, update, allowed paths and common-hash rejection passed\n";
}
