#include "MixxxIdentityCore.h"
#include <cassert>
#include <cstdio>
#include <iostream>
#include <unistd.h>

int main()
{
    using namespace rbmixxx;
    assert(titleInfo("Artista - Cancion | Mixxx")=="Artista - Cancion");
    assert(titleInfo("Mixxx").empty());
    assert(titleInfo("Preferencias | AnotherApp").empty());
    assert(titleInfo("A | B | Mixxx")=="A | B");
    char path[]="/tmp/rb-mixxx-identity-XXXXXX";
    int fd=mkstemp(path); assert(fd>=0); close(fd);
    sqlite3* db=nullptr; assert(sqlite3_open(path,&db)==SQLITE_OK);
    const char* fixture=
        "CREATE TABLE track_locations(id INTEGER PRIMARY KEY,location TEXT,filename TEXT);"
        "CREATE TABLE library(id INTEGER PRIMARY KEY,location INTEGER,artist TEXT,title TEXT,year TEXT,genre TEXT,bpm REAL,key_id INTEGER);"
        "INSERT INTO track_locations VALUES(1,'/local/uno.mp3','uno.mp3'),(2,'/local/dos.mp3','dos.mp3'),(3,'/local/tres.mp3','tres.mp3'),(4,'/local/cuatro.mp3','cuatro.mp3');"
        "INSERT INTO library VALUES(1,1,'Artista','Cancion','2024','Genero',90,14),(2,2,'','Solo titulo','2020','',95,15),(3,3,'','','','',0,0),(4,4,'Ártista','Canción','','',100,16);";
    assert(sqlite3_exec(db,fixture,nullptr,nullptr,nullptr)==SQLITE_OK);
    auto first=findIdentity(path,"Artista - Cancion");
    assert(first.path=="/local/uno.mp3" && first.artist=="Artista" && first.title=="Cancion" && first.bpm==90 && first.key==14);
    assert(findIdentity(path,"Solo titulo").path=="/local/dos.mp3");
    assert(findIdentity(path,"tres.mp3").path=="/local/tres.mp3");
    assert(findIdentity(path,"Ártista - Canción").path=="/local/cuatro.mp3");
    assert(findIdentity(path,"Cancion").path.empty());
    assert(findIdentity(path,"artista - Cancion").path.empty()); // exact, not guessing
    assert(findIdentity(path,"' OR 1=1 --").path.empty()); // bound SQL param
    assert(sqlite3_exec(db,"INSERT INTO library VALUES(5,2,'Artista','Cancion','2024','Genero',90,14);",nullptr,nullptr,nullptr)==SQLITE_OK);
    auto dup=findIdentity(path,"Artista - Cancion");
    assert(dup.path.empty() && dup.ambiguous);
    sqlite3_close(db);
    std::remove(path);
    assert(findIdentity(path,"Artista - Cancion").path.empty()); // no database created on missing file
    assert(access(path,F_OK)!=0);
    TitleGate gate;
    assert(gate.update(1,100));
    assert(!gate.sample("A",2499));
    assert(!gate.sample("A",2500));
    assert(gate.sample("A",3350));
    assert(!gate.sample("B",4200));
    assert(gate.sample("B",5050));
    assert(gate.update(2,5100));
    assert(!gate.sample("B",6000));
    assert(!gate.sample("B",7500));
    assert(gate.sample("B",8350));
    assert(gate.update(0,8500));
    assert(!gate.eligible(12000));
    std::cout<<"Mixxx exact read-only identity and stale-title tests passed\n";
}
