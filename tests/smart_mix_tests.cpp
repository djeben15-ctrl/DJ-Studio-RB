#include "LiveGenreCore.h"
#include "NextTrackCore.h"
#include <cassert>
#include <iostream>
#include <fstream>
#include <sstream>
#include <chrono>
int main(int argc,char** argv){
 using namespace rbsmart;
 assert(key("C")=="8B" && key("Am")=="8A" && key("Db")=="3B");
 assert(key("12a")=="12A" && key("C;D").empty() && compatible("12A","1A"));
 auto c=parseCatalog("artist,title,year,key,bpm,rank,genre,path,year_kind\nA,\"Title, one\",2000,8A,120,2,Pop,/local/a.mp3,release\nB,Other,2000,7A,130,1,Rock,,chart\nC,Old,1999,8A,120,1,Rock,,release\nD,Wrong,2000,9B,128,3,Pop,,release\n");
 assert(c.size()==4&&c[0].title=="Title, one");
 assert(recommend(c,2000,"8A",120,false,"","").size()==1);
 assert(recommend(c,2000,"8A",120,true,"","").size()==2);
 auto near=recommend(c,2000,"8A",120,true,"","",2);
 assert(near.size()==3 && near.front().year==2000 && near.back().year==1999);
 assert(recommend(c,2000,"8A",120,false,"A","Title, one").empty());
 assert(parseCatalog(serialize(c))[0].path=="/local/a.mp3");
 assert(parseCatalog(serialize(c),true)[0].path.empty());
 auto d=parseCatalog("song,artist,date,weeks_at_number_one,simplified_key,bpm,cdr_genre\nA,B,1980-01-01,5,Am,110,Pop\n",true);
 assert(d.size()==1 && d[0].key=="8A" && d[0].rank==1 && d[0].yearKind=="chart");
 assert(csv("a,\"unterminated").empty());
 auto library=parseCatalog("artist,title,year,key,bpm,rank,genre,path,year_kind,revision\nLocal,Song,0,8A,122,999999,,/music/song.mp3,library,123:45\n");
 assert(library.size()==1 && library[0].yearKind=="library" && library[0].revision=="123:45");
 assert(recommend(library,2000,"8A",120,true,"","",0).empty());
 assert(recommend(library,0,"8A",120,true,"","",-1).size()==1);
 assert(parseCatalog(serialize(library))[0].revision=="123:45");
 auto spotify=parseRanking("rank,uri,artist_names,track_name,streams\n1,spotify:track:1,Act,Track A,555\n2,spotify:track:2,\"Artist, Two\",Track B,444\n","Spotify","PE","regional-pe-weekly-2026-11-20.csv");
 assert(spotify.size()==2&&spotify[0].source=="Spotify"&&spotify[0].rank==1&&spotify[0].year==2026&&spotify[0].yearKind=="chart"&&spotify[0].key.empty());
 auto shazam=parseRanking("Rank,Title,Artist\n3,Song,Artist One\n","Shazam","Global","chart.csv");
 assert(shazam.size()==1&&shazam[0].year==0&&shazam[0].period.empty()&&shazam[0].key.empty());
 assert(parseCatalog(serialize(shazam)).size()==1&&parseCatalog(serialize(shazam))[0].source=="Shazam");
 auto oldSpotify=parseRanking("Position,Track Name,Artist,Streams,URL\n42,Test Song,Artist One,100,https://example.org\n","Spotify","Global","chart.csv");
 assert(oldSpotify.size()==1&&oldSpotify[0].rank==42&&oldSpotify[0].year==0);
 Hit metadata;metadata.artist="Artist One";metadata.title="Song";metadata.key="8A";metadata.bpm=120;metadata.year=2023;metadata.yearKind="library";metadata.path="/music/song.mp3";
 enrichRanking(shazam[0],metadata);assert(shazam[0].key=="8A"&&shazam[0].year==2023&&shazam[0].yearKind=="library"&&shazam[0].rank==3);
 assert(recommend(shazam,2023,"8A",120,false,"","").size()==1);
 assert(recommend(spotify,2026,"8A",120,true,"","").empty());
 assert(chartPeriod("regional-pe-2025-01-01.csv")=="2025-01-01");
 // The filtered search must preserve the established first-match and rank order.
 auto filtered=recommendFiltered(c,2000,"8A",120,true,"","",0,[](const Hit& h){return h.yearKind=="release";});
 assert(filtered.size()==1&&filtered[0].artist=="A");
 std::vector<Hit> large;large.reserve(50000);
 for(int i=0;i<50000;++i){Hit h;h.artist="Artist"+std::to_string(i%10000);h.title="Song";h.year=2020;h.key="8A";h.rank=i+1;large.push_back(h);}
 auto begin=std::chrono::steady_clock::now();
 auto fast=recommend(large,0,"8A",0,false,"Artist0","Song",-1);
 auto millis=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-begin).count();
 assert(fast.size()==50&&fast.front().artist=="Artist1"&&fast.back().rank==51);
 std::cout<<"50k catalog provisional key search: "<<millis<<" ms\n";
 // A song released in 2019 and resurfacing in a 2023 chart cannot match 2023
 // in any release-year mode, even if its key is exact.
 auto resurfaced=parseRanking("Rank,Title,Artist,Release Year,Chart Date,Key\n1,Old hit,Artist,2019,2023-06-01,8A\n","Shazam","PE","chart.csv");
 auto chartOnly=parseRanking("Rank,Title,Artist,Chart Date,Key\n2,Unknown release,Other,2023-06-01,8A\n","Spotify","PE","chart.csv");
 assert(resurfaced.size()==1&&resurfaced[0].year==2019&&resurfaced[0].chartYear==2023);
 assert(chartOnly.size()==1&&chartOnly[0].year==2023&&releaseConfidence(chartOnly[0])==0);
 auto ambiguous=parseCatalog("artist,title,year,key,bpm,rank\nA,B,2023,8A,100,1\n");
 assert(ambiguous.size()==1&&releaseConfidence(ambiguous[0])==0);
 auto both=resurfaced;both.push_back(chartOnly[0]);
 auto allow=[](const Hit&){return true;};
 assert(recommendByRelease(both,2023,"8A",120,false,"","",0,allow).empty());
 assert(recommendByRelease(both,2019,"8A",120,false,"","",0,allow).size()==1);
 assert(recommendByRelease(both,0,"8A",120,false,"","",0,allow).empty());
 assert(recommendByRelease(both,0,"8A",120,false,"","",-1,allow).size()==2);
 auto known=chartOnly[0];known.year=2018;known.yearKind="musicbrainz";
 enrichRanking(chartOnly[0],known);
 assert(chartOnly[0].year==2018&&chartOnly[0].chartYear==2023&&releaseConfidence(chartOnly[0])==4);
 assert(parseCatalog(serialize(chartOnly))[0].chartYear==2023);
 auto tag=known;tag.year=2023;tag.yearKind="library";
 enrichRanking(chartOnly[0],tag);assert(chartOnly[0].year==2018);
 // Independent criteria: year-only works with unknown reference/candidate Key,
 // excludes chart dates, and never reintroduces a tonal restriction.
 Hit a1;a1.artist="A";a1.title="Other key";a1.year=2005;a1.yearKind="release";a1.key="3B";a1.rank=2;
 Hit a2=a1;a2.artist="B";a2.title="No key";a2.key="";a2.rank=1;
 Hit a3=a1;a3.artist="C";a3.title="Harmonic";a3.year=2012;a3.key="7A";a3.rank=3;
 Hit a4=a1;a4.artist="D";a4.title="Same key";a4.year=2013;a4.key="8A";a4.rank=4;
 Hit a5=a1;a5.artist="E";a5.title="Chart only";a5.yearKind="chart";a5.key="8A";a5.rank=5;
 std::vector<Hit> options{a1,a2,a3,a4,a5};
 auto yOnly=recommendByRelease(options,2005,"",0,TonalFilter::any,"","",0,allow);
 assert(yOnly.size()==2&&yOnly[0].title=="No key"&&yOnly[1].title=="Other key");
 assert(recommendByRelease(options,2005,"8A",0,TonalFilter::any,"","",0,allow).size()==2);
 assert(recommendByRelease(options,0,"8A",0,TonalFilter::harmonic,"","",-1,allow).size()==3);
 assert(recommendByRelease(options,0,"8A",0,TonalFilter::exact,"","",-1,allow).size()==2);
 assert(recommendByRelease(options,2005,"8A",0,TonalFilter::harmonic,"","",0,allow).empty());
 assert(recommendByRelease(options,0,"",0,TonalFilter::any,"","",0,allow).empty());
 // Set planning: strictly respect release years, local availability and both
 // sides of a bridge, deduplicate source rows, never repeat a song/file.
 Hit seed;seed.artist="Start";seed.title="Opening";seed.key="8A";seed.bpm=95;seed.genre="Reggaeton";seed.year=2018;seed.yearKind="release";seed.path="/music/start.mp3";seed.rank=5;
 Hit middle=seed;middle.artist="Bridge";middle.title="Middle";middle.key="9A";middle.bpm=100;middle.path="/music/middle.mp3";middle.rank=50;
 Hit destination=seed;destination.artist="Target";destination.title="Destination";destination.key="10A";destination.bpm=105;destination.path="/music/end.mp3";destination.rank=1;
 Hit unknown=destination;unknown.artist="Unknown";unknown.title="Unknown";unknown.key="";unknown.bpm=0;unknown.path="";unknown.yearKind="chart";
 Hit wrongYear=middle;wrongYear.artist="Wrong";wrongYear.title="Year";wrongYear.year=2020;wrongYear.path="/music/wrong.mp3";
 Hit copy=middle;copy.rank=2;copy.source="Spotify";copy.path="";
 auto pool=setPool({seed,middle,destination,unknown,wrongYear,copy});
 assert(pool.size()==5);
 SetOptions settings;settings.firstYear=2018;settings.lastYear=2018;settings.genre="reggaeton";settings.maxBpmGap=6;
 std::vector<Hit> sequence{seed};
 auto recommendations=setSuggestions(pool,sequence,settings);
 assert(recommendations.size()==1&&pool[recommendations.front()].hit.title=="Middle");
 const auto bridgeIndex=findBridge(pool,sequence,destination,settings);
 assert(bridgeIndex<pool.size()&&pool[bridgeIndex].hit.title=="Middle");
 assert(!transition(seed,destination).smooth(6)&&transition(seed,middle).smooth(6)&&transition(middle,destination).smooth(6));
 auto change=destination;change.genre="Dembow";assert(transition(middle,change).genreChange);
 assert(targetTracks(60,2.5)==24);
 completeSet(pool,sequence,settings,24);
 assert(sequence.size()==3&&sequence[1].title=="Middle"&&sequence[2].title=="Destination");
 assert(setSuggestions(pool,sequence,settings).empty());
 settings.strict=false;settings.localOnly=false;settings.firstYear=settings.lastYear=0;settings.genre="";
 auto flexible=setSuggestions(pool,{seed},settings);
 assert(flexible.size()==4);
 assert(!transition(seed,unknown).smooth(6));
 std::cout<<"Set planner: year, library, dedup, transitions, bridge and target tests passed\n";
 // Recomendaciones en vivo: exact genre membership, local and harmonic ordering,
 // no cross-genre fallbacks and no duplicate seed or recording.
 assert(genreCodes("Reggaetón")==genreCodes("REGUETON"));
 assert(genreCodes("(17)")==genreCodes("Rock"));
 assert(genreCodes("Salsa; Bachata").size()==2);
 assert(genreCodes("Sin genero").empty()&&genreCodes("Unknown").empty());
 assert(genreFromFolder("/Music/Salsa/2020/track.mp3")=="salsa");
 assert(genreFromFolder("/Music/Random/Reggaeton Song.mp3").empty());
 assert(genreFromFolder("/Music/2024/track.mp3").empty());
 Hit now;now.artist="Singer";now.title="Playing";now.genre="Reggaetón";now.key="8A";now.bpm=95;now.path="/music/playing.mp3";
 Hit nearLive=now;nearLive.artist="Other";nearLive.title="Near";nearLive.genre="regueton";nearLive.path="/music/near.mp3";nearLive.bpm=96;
 Hit farLive=nearLive;farLive.title="Far";farLive.key="2B";farLive.bpm=125;farLive.path="/music/far.mp3";
 Hit wrongLive=nearLive;wrongLive.title="Wrong genre";wrongLive.genre="dembow";wrongLive.path="/music/wrong.mp3";
 Hit untagged=nearLive;untagged.title="Unknown";untagged.genre="";untagged.path="/music/unknown.mp3";
 Hit cloud=nearLive;cloud.title="Cloud";cloud.path="";cloud.source="Shazam";
 Hit duplicate=nearLive;duplicate.source="Spotify";duplicate.rank=1;duplicate.path="";
 std::vector<Hit> liveCatalog{now,wrongLive,farLive,untagged,cloud,duplicate,nearLive};
 LiveGenreIndex liveIndex;liveIndex.rebuild(liveCatalog);
 auto live=liveIndex.recommend(liveCatalog,now,[](const Hit&){return true;});
 assert(live.size()==3&&live[0].title=="Near"&&live[1].title=="Far"&&live[2].title=="Cloud");
 assert(live[0].path==nearLive.path);
 auto noGenre=now;noGenre.genre="";
 assert(liveIndex.recommend(liveCatalog,noGenre,[](const Hit&){return true;}).empty());
 auto otherGenre=now;otherGenre.genre="dembow";
 assert(liveIndex.recommend(liveCatalog,otherGenre,[](const Hit&){return true;}).size()==1);
 nearLive.genreOrigin="folder";nearLive.yearKind="library";nearLive.rank=999999;
 assert(parseCatalog(serialize({nearLive}))[0].genreOrigin=="folder");
 auto liveTag=nearLive;liveTag.genre="salsa";liveTag.genreOrigin="tag";enrichRanking(nearLive,liveTag);
 assert(nearLive.genre=="salsa"&&nearLive.genreOrigin=="tag");
 std::cout<<"Live genre: strict genre, synonyms, folder fallback and ranking passed\n";
 // Regression: DJ filenames prefixed by BPM, old genre taxonomies, empty
 // genre fields and a manual artist query must not leave the list unusable.
 auto dj=parseDjFileName("100 - Daddy Yankee - IMPACTO (In Flow) [XINO x MACTI]");
 assert(dj.artist=="Daddy Yankee"&&dj.title=="IMPACTO (In Flow) [XINO x MACTI]");
 auto fifty=parseDjFileName("50 Cent - In Da Club");assert(fifty.artist=="50 Cent");
 std::string wrongArtist="100",fullTitle="100 - Daddy Yankee - IMPACTO (In Flow) [XINO x MACTI]";
 assert(correctIdentity(fullTitle,wrongArtist,fullTitle)&&wrongArtist=="Daddy Yankee"&&fullTitle=="IMPACTO (In Flow) [XINO x MACTI]");
 assert(genreFromFolder("/DJ/01 - REGGAETON 2000-2010/Track.mp3")=="reggaeton");
 assert(genreFromFolder("/DJ/Salsa y Cumbia/song.mp3").empty());
 Hit daddy=now;daddy.artist="Daddy Yankee";daddy.title="Impacto";daddy.path="/DJ/Various/Impacto.mp3";daddy.genre="daddy";daddy.genreOrigin="manual";
 Hit otherDaddy=daddy;otherDaddy.title="Otro tema";otherDaddy.path="/DJ/Other/Otro tema.mp3";otherDaddy.genre="";
 auto unrelated=wrongLive;unrelated.artist="Other";unrelated.title="Different";
 std::vector<Hit> fallbackCatalog{daddy,otherDaddy,unrelated};
 LiveGenreIndex adaptiveIndex;adaptiveIndex.rebuild(fallbackCatalog);
 auto manualResult=adaptiveIndex.adaptive(fallbackCatalog,daddy,[](const Hit&){return true;});
 assert(manualResult.match==LiveMatch::artist&&manualResult.hits.size()==1&&manualResult.hits[0].title=="Otro tema");
 daddy.genre="reggaeton";daddy.genreOrigin="tag";
 auto folderMatch=otherDaddy;folderMatch.artist="Other artist";folderMatch.path="/DJ/Various/Other.mp3";
 fallbackCatalog={daddy,folderMatch};
 adaptiveIndex.rebuild(fallbackCatalog);
 auto fallbackResult=adaptiveIndex.adaptive(fallbackCatalog,daddy,[](const Hit&){return true;});
 assert(fallbackResult.match==LiveMatch::folder&&fallbackResult.hits.size()==1);
 assert(adaptiveIndex.adaptive(fallbackCatalog,daddy,[](const Hit&){return true;},false).hits.empty());
 Hit manualGenre;manualGenre.genre="reggaeton";manualGenre.genreOrigin="manual";
 adaptiveIndex.rebuild(liveCatalog);
 assert(adaptiveIndex.adaptive(liveCatalog,manualGenre,[](const Hit&){return true;}).match==LiveMatch::exact);
 Hit inferred=otherDaddy;inferred.genre="latin";inferred.genreOrigin="tag";inferred.path="/DJ/01 Reggaeton 2020/Track.mp3";improveFolderGenre(inferred);
 assert(inferred.genre=="reggaeton"&&inferred.genreOrigin=="folder");
 auto same1=now,same2=now,same3=now;same1.title="one";same2.title="two";same3.title="three";same1.path="/one";same2.path="/two";same3.path="/three";
 adaptiveIndex.rebuild({same1,same2,same3});assert(adaptiveIndex.estimatedArtistGenre(now.artist)=="reggaeton");
 std::cout<<"V1.9: prefix, manual artist, folder and fallback passed\n";
 // Measure cached index retrieval against a realistically sized DJ library.
 std::vector<Hit> bigLive;
 for(int i=0;i<25000;++i){auto h=now;h.title="Track "+std::to_string(i);h.path="/music/"+std::to_string(i)+".mp3";h.genre=i%5?"cumbia":"reggaeton";h.bpm=95+i%15;bigLive.push_back(h);}
 LiveGenreIndex bigLiveIndex;bigLiveIndex.rebuild(bigLive);
 auto liveBegin=std::chrono::steady_clock::now();
 auto quick=bigLiveIndex.recommend(bigLive,now,[](const Hit&){return true;});
 assert(quick.size()==60);
 std::cout<<"Live genre (25k songs): "<<std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-liveBegin).count()<<" ms\n";
 // V2.0: test a library matching the user's size, including cached audio facts.
 std::vector<Hit> offline;offline.reserve(33620);
 for(int i=0;i<33620;++i){
   Hit h;h.artist="Artist "+std::to_string(i%1000);h.title="Pista "+std::to_string(i);
   h.path="/music/dj/"+std::to_string(i)+".mp3";h.rank=999999;h.yearKind="library";
   h.bpm=90+i%30;h.key=i%2?"1A":"2A";h.revision="123:456:genre3:full";
   offline.push_back(std::move(h));
 }
 auto restored=parseCatalog(serialize(offline));
 assert(restored.size()==offline.size()&&restored[33619].bpm==offline[33619].bpm);
 assert(restored[33619].key=="1A"&&restored[33619].revision=="123:456:genre3:full");
 LiveGenreIndex liteIndex;liteIndex.rebuild(restored);
 Hit playing=restored[0];playing.genre.clear();
 const auto liteBegin=std::chrono::steady_clock::now();
 auto lite=liteIndex.adaptive(restored,playing,[](const Hit&){return true;});
 auto liteMillis=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-liteBegin).count();
 assert(lite.match==LiveMatch::artist&&lite.hits.size()==33);
 for(const auto& h:lite.hits)assert(h.path!=playing.path&&h.artist==playing.artist);
 // Replace the entire snapshot and rebuild: never retain rows from an old folder.
 restored.resize(1);liteIndex.rebuild(restored);
 assert(liteIndex.adaptive(restored,playing,[](const Hit&){return true;}).hits.empty());
 std::cout<<"V2.0: 33,620 cached paths; BPM/Key/revision round trip; no-genre search "<<liteMillis<<" ms; snapshot replacement passed\n";
 // V2.2 strict next-track recommendations and learned transitions.
 Hit playingDj;playingDj.artist="DJ Original";playingDj.title="Impact";playingDj.path="/disk/reggaeton/impact.mp3";
 playingDj.genre="reggaeton";playingDj.key="1A";playingDj.bpm=100;playingDj.year=2007;playingDj.yearKind="release";playingDj.rank=999999;
 auto candidate=[&](std::string name,std::string keyCode,double bpm,std::string genre) {
     Hit h=playingDj;h.artist=name;h.title=name+" song";h.path="/disk/reggaeton/"+name+".mp3";h.key=keyCode;h.bpm=bpm;h.genre=genre;return h;
 };
 auto closeDj=candidate("A", "1A",101,"reggaeton"),learnedDj=candidate("B","1A",101,"reggaeton");
 auto harmonicDj=candidate("C","2A",103,"reggaeton"),badTempo=candidate("Fast","1A",130,"reggaeton");
 auto badKey=candidate("Wrong","5B",100,"reggaeton"),unrelatedDj=candidate("Rock","1A",100,"rock");
 auto partialDj=candidate("Partial","",101,"reggaeton"),relatedDj=candidate("Family","1A",100,"dembow");
 auto unknownDj=candidate("Unknown","1A",102,""),remoteDj=candidate("Remote","1A",100,"reggaeton");remoteDj.path.clear();
 auto offDisk=candidate("Offline","1A",100,"reggaeton");offDisk.path="/other/outside.mp3";
 std::vector<Hit> ordered{playingDj,closeDj,learnedDj,harmonicDj,badTempo,badKey,unrelatedDj,partialDj,relatedDj,unknownDj,remoteDj,offDisk};
 LiveGenreIndex nextIndex;nextIndex.rebuild(ordered);NextTrackModel model;
 const auto allowedDisk=[](const Hit& h){return h.path.rfind("/disk/",0)==0;};
 auto strict=nextTracks(ordered,nextIndex,playingDj,model,allowedDisk);
 assert(strict.size()==5&&strict[0].index==1&&strict[1].index==2&&strict[2].index==3);
 assert(strict[3].fit==NextFit::partial&&strict[4].fit==NextFit::unknownGenre);
 for(auto& x:strict)assert(x.index!=4&&x.index!=5&&x.index!=6&&x.index!=8&&x.index!=10&&x.index!=11);
 auto expanded=nextTracks(ordered,nextIndex,playingDj,model,allowedDisk,true);
 assert(expanded.size()==6&&expanded[4].fit==NextFit::related);
 assert(nextTracks(ordered,nextIndex,playingDj,model,allowedDisk,false,"B").size()==1);
 auto seedNoAudio=playingDj;seedNoAudio.key.clear();seedNoAudio.bpm=0;
 assert(nextTracks(ordered,nextIndex,seedNoAudio,model,allowedDisk).empty());
 assert(!model.observe(playingDj));assert(model.observe(learnedDj));
 auto noRepeat=nextTracks(ordered,nextIndex,playingDj,model,allowedDisk);
 assert(std::none_of(noRepeat.begin(),noRepeat.end(),[](const NextChoice& x){return x.index==2;}));
 NextTrackModel restoredModel;restoredModel.restore(model.serialize());
 assert(restoredModel.bonus("djoriginal","b")>0);
 auto personalized=nextTracks(ordered,nextIndex,playingDj,restoredModel,allowedDisk);
 assert(personalized.front().index==2&&personalized.front().learned>0);
 // Same BPM alone is insufficient for a known incompatible key or genre.
 assert(std::none_of(personalized.begin(),personalized.end(),[](const NextChoice& x){return x.index==5||x.index==6;}));
 LiveGenreIndex realSizeIndex;realSizeIndex.rebuild(offline);
 auto realSeed=offline[0];realSeed.genre="";realSeed.key="2A";realSeed.bpm=100;
 const auto startNext=std::chrono::steady_clock::now();
 auto realMatches=nextTracks(offline,realSizeIndex,realSeed,NextTrackModel{},[](const Hit&){return true;});
 assert(realMatches.size()==100);
 std::cout<<"V2.2 strict disk, tempo, harmonic, genre, recent-track and learning tests; 33,620 tracks: "<<std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-startNext).count()<<" ms\\n";
 if(argc>1){
     std::ifstream f(argv[1]);std::ostringstream stream;stream<<f.rdbuf();
     auto bundled=parseCatalog(stream.str(),true);
     assert(bundled.size()>1100);
     size_t valid=0;for(auto& h:bundled){if(!h.key.empty())++valid;assert(h.yearKind=="chart"&&h.path.empty());}
     assert(valid>1000);
     assert(!recommend(bundled,2022,"8A",120,true,"","",2).empty());
     std::cout<<"Bundled chart: "<<bundled.size()<<" records, "<<valid<<" usable keys\n";
 }
 if(argc>2){
     std::ifstream f(argv[2]);std::ostringstream stream;stream<<f.rdbuf();
     const auto dated=parseCatalog(stream.str(),true);
     assert(dated.size()>800);
     for(auto& h:dated){assert(releaseConfidence(h)==2&&h.source=="Spotify"&&!h.key.empty());}
     const auto matches=recommendByRelease(dated,2022,"8A",120,false,"","",0,[](const Hit&){return true;});
     assert(!matches.empty());for(const auto& h:matches)assert(h.year==2022&&h.key=="8A");
     std::cout<<"Dated catalog: "<<dated.size()<<" entries; strict 2022 + 8A test passed\n";
 }
 std::cout<<"Smart Mix core: all tests passed\n";
}
