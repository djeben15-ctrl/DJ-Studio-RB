#pragma once
#include "DJRecognitionCore.h"
#include <sqlite3.h>

namespace rbsmart::recognition {
// Only derived local hashes and file paths are persisted; not audio.
// Each file is committed independently, so cancellation can resume.
class Store {
    sqlite3* db=nullptr;
    sqlite3_stmt* search=nullptr;
    bool healthy=false;
    std::string problem;
    struct Statement {
        sqlite3_stmt* s=nullptr;
        Statement(sqlite3* db,const char* sql){sqlite3_prepare_v2(db,sql,-1,&s,nullptr);}
        ~Statement(){if(s)sqlite3_finalize(s);}
        explicit operator bool()const{return s!=nullptr;}
        void reset(){sqlite3_reset(s);sqlite3_clear_bindings(s);}
    };
    bool exec(const char* s){
        char* err=nullptr;const auto rc=sqlite3_exec(db,s,nullptr,nullptr,&err);
        if(rc!=SQLITE_OK){problem=err?err:"SQLite error";if(err)sqlite3_free(err);return false;}
        return true;
    }
    static void bind(sqlite3_stmt* s,int i,const std::string& v){sqlite3_bind_text(s,i,v.c_str(),-1,SQLITE_TRANSIENT);}
public:
    explicit Store(const std::string& path){
        if(sqlite3_open_v2(path.c_str(),&db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE,nullptr)!=SQLITE_OK){problem="No se pudo abrir indice local";return;}
        sqlite3_busy_timeout(db,3000);
        healthy=exec("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA temp_store=MEMORY;"
            "CREATE TABLE IF NOT EXISTS rec_tracks(id INTEGER PRIMARY KEY,path TEXT UNIQUE NOT NULL,revision TEXT NOT NULL);"
            "CREATE TABLE IF NOT EXISTS rec_marks(h INTEGER NOT NULL,track INTEGER NOT NULL,frame INTEGER NOT NULL);"
            "CREATE INDEX IF NOT EXISTS rec_hash ON rec_marks(h);"
            "CREATE INDEX IF NOT EXISTS rec_track ON rec_marks(track);");
        if(healthy&&sqlite3_prepare_v2(db,"SELECT track,frame FROM rec_marks WHERE h=? LIMIT 101",-1,&search,nullptr)!=SQLITE_OK){healthy=false;problem="No se pudo consultar indice";}
    }
    ~Store(){if(search)sqlite3_finalize(search);if(db)sqlite3_close(db);}
    Store(const Store&)=delete;Store& operator=(const Store&)=delete;
    bool ok()const{return healthy;}
    std::string error()const{return problem;}
    int idFor(const std::string& path,const std::string& revision)
    {
        Statement s(db,"SELECT id FROM rec_tracks WHERE path=? AND revision=?");
        if(!s)return 0;
        bind(s.s,1,path);bind(s.s,2,revision);
        return sqlite3_step(s.s)==SQLITE_ROW?sqlite3_column_int(s.s,0):0;
    }
    bool put(const std::string& path,const std::string& revision,const std::vector<Mark>& marks)
    {
        if(!healthy||marks.empty()||!exec("BEGIN IMMEDIATE"))return false;
        bool success=false;
        {
            Statement lookup(db,"SELECT id FROM rec_tracks WHERE path=?");
            Statement add(db,"INSERT INTO rec_tracks(path,revision) VALUES(?,?)");
            Statement update(db,"UPDATE rec_tracks SET revision=? WHERE id=?");
            Statement clear(db,"DELETE FROM rec_marks WHERE track=?");
            Statement insert(db,"INSERT INTO rec_marks(h,track,frame) VALUES(?,?,?)");
            if(lookup&&add&&update&&clear&&insert){
                bind(lookup.s,1,path);const auto r=sqlite3_step(lookup.s);int id=0;
                if(r==SQLITE_ROW){id=sqlite3_column_int(lookup.s,0);lookup.reset();bind(update.s,1,revision);sqlite3_bind_int(update.s,2,id);
                    success=sqlite3_step(update.s)==SQLITE_DONE;
                    sqlite3_bind_int(clear.s,1,id);success=success&&sqlite3_step(clear.s)==SQLITE_DONE;
                }else if(r==SQLITE_DONE){
                    bind(add.s,1,path);bind(add.s,2,revision);success=sqlite3_step(add.s)==SQLITE_DONE;
                    if(success)id=int(sqlite3_last_insert_rowid(db));
                }
                if(success&&id>0)for(const auto& m:marks){
                    sqlite3_bind_int64(insert.s,1,m.hash);sqlite3_bind_int(insert.s,2,id);sqlite3_bind_int(insert.s,3,m.frame);
                    if(sqlite3_step(insert.s)!=SQLITE_DONE){success=false;break;}insert.reset();
                }
                else success=false;
            }
        }
        if(success&&exec("COMMIT"))return true;
        exec("ROLLBACK");if(problem.empty())problem="No se pudo guardar huellas";return false;
    }
    // Only current, verified local IDs qualify. A global common hash remains
    // ignored rather than using a truncated list to fabricate uniqueness.
    std::vector<Posting> lookup(uint32_t h,const std::unordered_set<int>& allowed){
        std::vector<Posting> out;if(!search)return out;
        sqlite3_bind_int64(search,1,h);int total=0,rc=SQLITE_ROW;
        while((rc=sqlite3_step(search))==SQLITE_ROW){
            ++total;const int id=sqlite3_column_int(search,0);
            if(allowed.count(id))out.push_back({id,sqlite3_column_int(search,1)});
        }
        sqlite3_reset(search);sqlite3_clear_bindings(search);
        if(total>postingLimit||rc!=SQLITE_DONE)out.clear();
        return out;
    }
};
}
