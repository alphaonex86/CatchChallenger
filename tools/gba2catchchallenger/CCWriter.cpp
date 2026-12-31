#include "CCWriter.hpp"
#include "Gen3Text.hpp"
#include "OverworldSprite.hpp"

#include <QByteArray>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <thread>
#include <unordered_set>
#include <vector>
#include <zstd.h>

// libtiled — render the written .tmx exactly as map2png / the client do.
#include <mapreader.h>
#include <map.h>
#include <layer.h>
#include <tilelayer.h>
#include <maprenderer.h>
#include <orthogonalrenderer.h>

std::string ItemResolver::normName(const std::string &s)
{
    std::string out;
    out.reserve(s.size());
    std::size_t i=0;
    while(i<s.size())
    {
        const unsigned char c=static_cast<unsigned char>(s[i]);
        if(c==0xC3 && i+1<s.size())
        {
            // UTF-8 Latin-1 supplement: fold the accented vowel to its base.
            const unsigned char d=static_cast<unsigned char>(s[i+1]);
            char base=0;
            if(d>=0xA0 && d<=0xA5) base='a';
            else if(d>=0xA8 && d<=0xAB) base='e';
            else if(d>=0xAC && d<=0xAF) base='i';
            else if(d>=0xB2 && d<=0xB6) base='o';
            else if(d>=0xB9 && d<=0xBC) base='u';
            else if(d==0xA7) base='c';
            else if(d==0xB1) base='n';
            if(base!=0)
            {
                out.push_back(base);
                i+=2;
            }
            else
            {
                out.push_back(static_cast<char>(c));
                i++;
            }
        }
        else
        {
            out.push_back(static_cast<char>(std::tolower(c)));
            i++;
        }
    }
    return out;
}

int ItemResolver::resolve(const std::string &normalizedName) const
{
    std::unordered_map<std::string,uint16_t>::const_iterator it=baseByName.find(normalizedName);
    if(it!=baseByName.cend())
        return it->second;
    // "tm06" -> "tm06 toxic" (curated libraries append the move name)
    if(normalizedName.size()>=3 && normalizedName.size()<=4 &&
       (normalizedName.compare(0,2,"tm")==0 || normalizedName.compare(0,2,"hm")==0))
    {
        const std::string pre=normalizedName+" ";
        it=baseByName.begin();
        while(it!=baseByName.cend())
        {
            if(it->first.compare(0,pre.size(),pre)==0)
                return it->second;
            ++it;
        }
    }
    return -1;
}

ItemResolver::ItemResolver() :
    selfContained(false)
{
}

CCWriter::CCWriter(const GbaRom &rom,
                   const Decoder &decoder,
                   const TilesetBuilder &tilesets,
                   const Naming &naming,
                   const Wild &wild,
                   const std::string &fireredDir,
                   SkinResolver &skins,
                   const ItemResolver &items) :
    rom_(rom),
    decoder_(decoder),
    tilesets_(tilesets),
    naming_(naming),
    wild_(wild),
    script_(rom),
    fireredDir_(fireredDir),
    skins_(skins),
    guardLayers_(0),
    guardMasked_(0),
    guardTopMaps_(0),
    guardTopCover_(0),
    renderLayers_(0),
    renderInvisible_(0),
    writeFailed_(false),
    itemsTotal_(0),
    itemsDropped_(0),
    itemsByName_(0),
    bouldersTotal_(0),
    wildMonsTotal_(0),
    items_(items)
{
    // Music refs are relative to the LABEL ROOT: the client resolves them as
    // datapackPathMain()+ref where datapackPathMain()="datapack/map/main/<label>/"
    // — so the prefix is simply "music" (the songs live under <label>/music/).
    // (gen2's zone files use exactly this form.)
    musicRefPrefix_="music";

    // Name each BGM after a representative map (the map path slug), so the opus is
    // "viridian-city.opus" not "song-292.opus".  A song is used by many maps; we
    // prefer a town/outdoor map (mapType<8) as the name, then fall back to any
    // named map.  Two passes keep it deterministic (maps() is in ROM order); a slug
    // already taken by another song gets the id appended to stay unique on disk.
    std::unordered_set<std::string> usedSlug;
    int pass=0;
    while(pass<2)
    {
        const std::vector<DecodedMap> &maps=decoder_.maps();
        size_t i=0;
        while(i<maps.size())
        {
            const DecodedMap &m=maps[i];
            uint16_t id=m.music;
            bool valid=(id!=0 && id!=0xFFFF);
            if(valid && songNames_.find(id)==songNames_.cend())
            {
                bool outdoor=(m.mapType<8);
                if(pass==1 || outdoor)
                {
                    const std::string &path=naming_.pathFor(m.group,m.map);
                    std::string slug;
                    std::string::size_type s=path.find_last_of('/');
                    slug=(s==std::string::npos)?path:path.substr(s+1);
                    if(!slug.empty())
                    {
                        if(usedSlug.find(slug)!=usedSlug.cend())
                            slug=slug+"-"+std::to_string(id);
                        usedSlug.insert(slug);
                        songNames_[id]=slug;
                    }
                }
            }
            i++;
        }
        pass++;
    }
}

std::string CCWriter::musicFileBase(uint16_t songId) const
{
    std::unordered_map<uint16_t,std::string>::const_iterator it=songNames_.find(songId);
    if(it!=songNames_.cend())
        return it->second;
    return std::string("song-")+std::to_string(songId); // no named map uses it
}

// Resolve a Gen3 item id to the reference string for the "item" property:
// numeric id (self-contained or name-matched in the base) or the lowercase
// name as a future-proof fallback.  Empty = unknown id, skip the object.
std::string CCWriter::itemRefOf(int gen3Id, bool *byName)
{
    *byName=false;
    std::unordered_map<uint16_t,std::string>::const_iterator nm=
        items_.gen3Name.find(static_cast<uint16_t>(gen3Id));
    if(items_.selfContained)
    {
        if(nm==items_.gen3Name.cend())
            return std::string(); // not in the ROM's own item table
        return std::to_string(gen3Id);
    }
    if(nm==items_.gen3Name.cend() || nm->second.empty())
        return std::string();
    std::unordered_map<std::string,uint16_t>::const_iterator base=
        items_.baseByName.find(nm->second);
    if(base!=items_.baseByName.cend())
        return std::to_string(base->second);
    *byName=true;
    return nm->second;
}

// Render the map's tile layers (all of them, or all but hideIndex) with libtiled,
// exactly as the client/map2png do, into an ARGB image.  Object groups are
// skipped (only tile layers matter, and skipping them avoids map2png's known
// stale-back-pointer crash).  Same painter setup for every call so the resulting
// images are directly comparable.
static QImage renderTiledLayers(const Tiled::MapRenderer &renderer,
                                const QList<Tiled::Layer *> &layers,
                                const QRect &bounds, int hideIndex)
{
    QImage img(bounds.size(),QImage::Format_ARGB32_Premultiplied);
    img.fill(0);
    QPainter p(&img);
    p.translate(-bounds.topLeft());
    int i=0;
    while(i<layers.size())
    {
        Tiled::Layer *L=layers.at(i);
        if(i!=hideIndex && L->isTileLayer())
            renderer.drawTileLayer(&p,L->asTileLayer(),QRectF(bounds));
        i++;
    }
    p.end();
    return img;
}

std::string CCWriter::relPath(const std::string &fromPath, const std::string &toPath)
{
    // Split into components.
    std::vector<std::string> f,t;
    std::string cur;
    size_t i=0;
    while(i<=fromPath.size())
    {
        if(i==fromPath.size() || fromPath[i]=='/')
        {
            if(!cur.empty()) f.push_back(cur);
            cur.clear();
        }
        else
            cur.push_back(fromPath[i]);
        i++;
    }
    cur.clear();
    i=0;
    while(i<=toPath.size())
    {
        if(i==toPath.size() || toPath[i]=='/')
        {
            if(!cur.empty()) t.push_back(cur);
            cur.clear();
        }
        else
            cur.push_back(toPath[i]);
        i++;
    }
    // from's directory = all but the last component.
    if(!f.empty())
        f.pop_back();
    // common prefix.
    size_t p=0;
    while(p<f.size() && p<t.size() && f[p]==t[p])
        p++;
    std::string out;
    size_t up=p;
    while(up<f.size())
    {
        out+="../";
        up++;
    }
    size_t k=p;
    while(k<t.size())
    {
        out+=t[k];
        if(k+1<t.size())
            out+="/";
        k++;
    }
    return out;
}

// A tile layer is emitted only when it holds at least one real tile.  We test the
// actual cell content (not the per-terrain "any*" flags): a flag can be set while
// every placed gid is 0 (a cell whose ground tile has no graphics), which would
// otherwise write an all-zero layer that renders nothing — exactly the empty
// LedgesLeft/Collisions layers the engine and both visibility guards already skip.
static bool layerHasTile(const std::vector<uint32_t> &gids)
{
    size_t i=0;
    while(i<gids.size())
    {
        if(gids[i]!=0)
            return true;
        i++;
    }
    return false;
}

// One tile <layer> element; data is the already-encoded payload from encodeLayer.
static void emitTileLayer(std::ostream &out, int &layerId, const char *name,
                          uint32_t w, uint32_t h, const std::string &data, const bool visible=true)
{
    out << " <layer id=\"" << layerId++ << "\" name=\"" << name << "\" width=\"" << w << "\" height=\"" << h
        << (visible ? "\">\n" : "\" visible=\"0\">\n");
    out << "  <data encoding=\"base64\" compression=\"zstd\">" << data << "</data>\n </layer>\n";
}

std::string CCWriter::encodeLayer(const std::vector<uint32_t> &gids) const
{
    // Serialise as little-endian u32 (the Tiled on-disk layout).
    std::vector<uint8_t> raw;
    raw.resize(gids.size()*4);
    size_t i=0;
    while(i<gids.size())
    {
        uint32_t g=gids[i];
        raw[i*4+0]=static_cast<uint8_t>(g & 0xFF);
        raw[i*4+1]=static_cast<uint8_t>((g>>8) & 0xFF);
        raw[i*4+2]=static_cast<uint8_t>((g>>16) & 0xFF);
        raw[i*4+3]=static_cast<uint8_t>((g>>24) & 0xFF);
        i++;
    }
    size_t bound=ZSTD_compressBound(raw.size());
    std::vector<uint8_t> comp;
    comp.resize(bound);
    // Always the maximum zstd level (currently 22).  Layers are tiny so the zstd
    // window collapses to the input size — any level decodes identically on the
    // engine; we just want the smallest on-disk map.
    size_t got=ZSTD_compress(comp.data(),bound,raw.data(),raw.size(),ZSTD_maxCLevel());
    if(ZSTD_isError(got))
    {
        std::cerr << "zstd compress failed: " << ZSTD_getErrorName(got) << std::endl;
        return std::string();
    }
    QByteArray ba(reinterpret_cast<const char *>(comp.data()),static_cast<int>(got));
    QByteArray b64=ba.toBase64();
    return std::string(b64.constData(),static_cast<size_t>(b64.size()));
}

std::string CCWriter::skinFor(uint8_t graphicsId)
{
    std::unordered_map<uint8_t,std::string>::const_iterator it=skinCache_.find(graphicsId);
    if(it!=skinCache_.cend())
        return it->second;
    // Extract the NPC's overworld sprite (only real 16x32 characters pass the
    // filters in OverworldSprite::render) and reuse-or-add via the resolver.
    // A null sprite means "not a character" -> empty, and the caller drops the
    // bot rather than placing a nonsense one.
    QImage sprite=OverworldSprite::render(rom_,graphicsId);
    std::string name;
    if(!sprite.isNull())
        name=skins_.resolve(sprite);
    skinCache_[graphicsId]=name;
    return name;
}

std::string CCWriter::staticSkinFor(uint8_t graphicsId)
{
    std::unordered_map<uint8_t,std::string>::const_iterator it=staticSkinCache_.find(graphicsId);
    if(it!=staticSkinCache_.cend())
        return it->second;
    // The static pose repeated as a full 48x96 trainer sheet: a static
    // monster's OW graphic is a pose, not a 16x32 walking sheet, and the
    // client slices trainer.png into fixed 16x24 cells.
    QImage sprite=OverworldSprite::renderStaticSheet(rom_,graphicsId);
    std::string name;
    if(!sprite.isNull())
        name=skins_.resolve(sprite);
    staticSkinCache_[graphicsId]=name;
    return name;
}

// Gen3 movement type -> CatchChallenger bot lookAt: the wander types (2-6)
// become "move", the static facings map straight, everything else faces down.
static const char *lookAtOf(uint8_t movementType)
{
    if(movementType>=0x2 && movementType<=0x6)
        return "move";
    switch(movementType)
    {
        case 0x7: return "top";   // MOVEMENT_TYPE_FACE_UP
        case 0x9: return "left";
        case 0xA: return "right";
        default:  return "bottom";
    }
}

std::vector<CCWriter::MapBot> CCWriter::collectBots(const DecodedMap &map)
{
    std::vector<MapBot> bots;
    std::unordered_set<int> usedId;
    uint32_t w=static_cast<uint32_t>(map.width);
    uint32_t h=static_cast<uint32_t>(map.height);
    // Skinned NPCs keep their Gen3 local id.  A null skin means "not a real
    // character" (item/decoration object-event) and is dropped.
    size_t ni=0;
    while(ni<map.npcs.size())
    {
        const DecodedNpc &npc=map.npcs[ni];
        // Strength boulders become StrengthBoulder objects, breakable rocks
        // RockSmash layer tiles, berry trees Dirt cells — none is a bot.
        if(npc.graphicsId!=rom_.game().boulderGfx && npc.graphicsId!=rom_.game().rockGfx &&
           npc.graphicsId!=rom_.game().berryGfx)
        {
            std::string skin=skinFor(npc.graphicsId);
            if(skin.empty() && npc.scriptPtr!=0 &&
               Gen3Script::findItemOf(rom_,npc.scriptPtr)<0)
            {
                // A static one-off MONSTER (setwildbattle script — Mewtwo, the
                // birds, Snorlax, the fake-item Electrode): its OW graphic is
                // not a 16x32 character so render() dropped it; rip the
                // native-size pose instead so the monster stays visible on map.
                // (A REAL item ball — the finditem macro — is already emitted
                // as an item object and must never become a bot.)
                ScriptResult res=script_.classify(npc.trainerType,npc.scriptPtr);
                if(res.kind==BotKind::WildMon)
                    skin=staticSkinFor(npc.graphicsId);
            }
            if(!skin.empty() && npc.x>=0 && npc.y>=0 &&
               static_cast<uint32_t>(npc.x)<w && static_cast<uint32_t>(npc.y)<h)
            {
                int id=npc.localId;
                while(usedId.find(id)!=usedId.cend())
                    id++;
                usedId.insert(id);
                MapBot b;
                b.id=id;
                b.x=npc.x;
                b.y=npc.y;
                b.skin=skin;
                b.trainerType=npc.trainerType;
                b.movementType=npc.movementType;
                b.radius=npc.radius;
                b.scriptPtr=npc.scriptPtr;
                b.isSign=false;
                bots.push_back(b);
            }
        }
        ni++;
    }
    // Script signs (the "press A" text panels, bg-event kind 0..4) become
    // skinless text bots, defined in the .xml so they are not dangling.
    size_t si=0;
    while(si<map.signs.size())
    {
        const DecodedSign &sign=map.signs[si];
        if(sign.kind<5 && sign.scriptPtr!=0 && sign.x>=0 && sign.y>=0 &&
           static_cast<uint32_t>(sign.x)<w && static_cast<uint32_t>(sign.y)<h)
        {
            int id=1;
            while(usedId.find(id)!=usedId.cend())
                id++;
            usedId.insert(id);
            MapBot b;
            b.id=id;
            b.x=sign.x;
            b.y=sign.y;
            b.skin.clear();
            b.trainerType=0;
            b.movementType=0;
            b.radius=0;
            b.scriptPtr=sign.scriptPtr;
            b.isSign=true;
            bots.push_back(b);
        }
        si++;
    }
    return bots;
}


void CCWriter::layerVisibilityGuard(const DecodedMap &map,
                                    const std::vector<uint32_t> &walkable,
                                    const std::vector<uint32_t> &grass, bool anyGrass,
                                    const std::vector<uint32_t> &water, bool anyWater,
                                    const std::vector<uint32_t> &ledgeUp,
                                    const std::vector<uint32_t> &ledgeDown,
                                    const std::vector<uint32_t> &ledgeLeft,
                                    const std::vector<uint32_t> &ledgeRight, bool anyLedge,
                                    const std::vector<uint32_t> &collisions,
                                    const std::vector<uint32_t> &walkbehind, bool anyOver)
{
    size_t cells=walkable.size();
    // The only layer that can fully hide a layer below it is WalkBehind, when its
    // lifted over-tile is 100% opaque (the semantic markers are semi-transparent,
    // and Walkable is the bottom layer).  Pre-mark those masking cells.
    std::vector<char> masking(cells,0);
    if(anyOver)
    {
        size_t c=0;
        while(c<cells)
        {
            if(walkbehind[c]!=0)
            {
                uint16_t mt=static_cast<uint16_t>(map.blockAt(rom_,c%static_cast<uint32_t>(map.width),c/static_cast<uint32_t>(map.width))&0x3FF);
                if(tilesets_.overOpaque(map,mt))
                    masking[c]=1;
            }
            c++;
        }
    }
    // For each tile layer (bottom -> top), require >=1 cell that has the layer's
    // tile AND is not masked by an opaque tile above (WalkBehind itself is top).
    struct LG { const char *name; const std::vector<uint32_t> *data; bool top; bool present; };
    LG layers[]={
        {"Walkable",&walkable,false,true},
        {"Grass",&grass,false,anyGrass},
        {"Water",&water,false,anyWater},
        {"LedgesUp",&ledgeUp,false,anyLedge},
        {"LedgesDown",&ledgeDown,false,anyLedge},
        {"LedgesLeft",&ledgeLeft,false,anyLedge},
        {"LedgesRight",&ledgeRight,false,anyLedge},
        {"Collisions",&collisions,false,true},
        {"WalkBehind",&walkbehind,true,anyOver},
    };
    std::string myPath=naming_.pathFor(map.group,map.map);
    size_t li=0;
    while(li<sizeof(layers)/sizeof(layers[0]))
    {
        const LG &L=layers[li];
        if(L.present)
        {
            bool hasTile=false,visible=false;
            size_t c=0;
            while(c<cells)
            {
                if((*L.data)[c]!=0)
                {
                    hasTile=true;
                    if(L.top || masking[c]==0)
                    {
                        visible=true;
                        break;
                    }
                }
                c++;
            }
            if(hasTile)
            {
                guardLayers_++;
                if(!visible)
                {
                    guardMasked_++;
                    if(guardMaskedList_.size()<20)
                        guardMaskedList_.push_back(myPath+" / "+L.name);
                }
            }
        }
        li++;
    }
    // Second guard: the last/top tile layer (WalkBehind in general) must NOT be a
    // FULL-SURFACE 100%-opaque cover — a fully-opaque over-tile on EVERY cell would
    // hide every layer below it (the whole map would render as just WalkBehind).
    if(anyOver)
    {
        guardTopMaps_++;
        bool fullCover=true;
        size_t c=0;
        while(c<cells)
        {
            // a cell breaks the cover if WalkBehind is empty there OR its over-tile
            // is not 100% opaque (masking[c] was set only for fully-opaque overs).
            if(walkbehind[c]==0 || masking[c]==0)
            {
                fullCover=false;
                break;
            }
            c++;
        }
        if(fullCover)
        {
            guardTopCover_++;
            if(guardTopCoverList_.size()<20)
                guardTopCoverList_.push_back(myPath+" / WalkBehind");
        }
    }
}

bool CCWriter::writeAll()
{
    const std::vector<DecodedMap> &maps=decoder_.maps();
    size_t i=0;
    while(i<maps.size())
    {
        writeMap(maps[i]);
        writeMapXml(maps[i]);
        i++;
    }
    writeInformations();
    writeStart();
    writeZones();
    // The .tmx files reference items.tsx; write it before the render guard reloads them.
    flushItemTileset();
    std::cout << "CCWriter: wrote " << maps.size() << " maps to " << fireredDir_
              << " (" << itemsTotal_ << " items on map, " << itemsByName_
              << " by name pending items.xml, " << itemsDropped_ << " dropped, "
              << bouldersTotal_ << " strength boulders, " << wildMonsTotal_
              << " static monsters)" << std::endl;
    if(guardMasked_==0)
        std::cout << "CCWriter GUARD layer-visibility: PASS (" << guardLayers_
                  << " tile layers, each visible when toggled)" << std::endl;
    else
    {
        std::cout << "CCWriter GUARD layer-visibility: FAIL (" << guardMasked_ << "/"
                  << guardLayers_ << " layers fully hidden by an opaque tile above):" << std::endl;
        size_t k=0;
        while(k<guardMaskedList_.size()){ std::cout << "  " << guardMaskedList_[k] << std::endl; k++; }
    }
    if(guardTopCover_==0)
        std::cout << "CCWriter GUARD top-layer-cover: PASS (" << guardTopMaps_
                  << " WalkBehind layers, none a full 100%-opaque cover)" << std::endl;
    else
    {
        std::cout << "CCWriter GUARD top-layer-cover: FAIL (" << guardTopCover_
                  << " WalkBehind layers fully cover the map with opaque tiles, hiding everything below):" << std::endl;
        size_t k=0;
        while(k<guardTopCoverList_.size()){ std::cout << "  " << guardTopCoverList_[k] << std::endl; k++; }
    }
    renderVisibilityGuard();
    return !writeFailed_ && guardMasked_==0 && guardTopCover_==0 && renderInvisible_==0;
}

// Per-thread accumulator + the shared render queue for the parallel guard.
struct RenderGuardResult {
    int layers;
    int invisible;
    std::vector<std::string> list;
    RenderGuardResult() : layers(0), invisible(0) {}
};
struct RenderGuardQueue {
    const std::vector<std::unique_ptr<Tiled::Map> > *maps;
    const std::vector<std::string> *tmxPaths;
    const std::string *fireredDir;
    std::atomic<size_t> next;
};

// One worker: pull the next map index off the shared queue, render it (baseline
// then each non-empty tile layer hidden) and record any layer whose hide does not
// change the pixels.  Reads only the shared (already-loaded) maps + cached
// tilesets and writes its OWN QImages + result, so no locking is needed.
static void renderGuardWorker(RenderGuardQueue *q, RenderGuardResult *out)
{
    while(true)
    {
        size_t idx=q->next.fetch_add(1);
        if(idx>=q->maps->size())
            break;
        Tiled::Map *map=(*q->maps)[idx].get();
        if(map==nullptr)
            continue;
        Tiled::OrthogonalRenderer renderer(map);
        QRect bounds=renderer.mapBoundingRect();
        if(bounds.width()<=0 || bounds.height()<=0)
            continue;
        const QList<Tiled::Layer *> &layers=map->layers();
        QImage baseline=renderTiledLayers(renderer,layers,bounds,-1);
        int i=0;
        while(i<layers.size())
        {
            Tiled::Layer *L=layers.at(i);
            if(L->isTileLayer() && L->isVisible() && !L->asTileLayer()->isEmpty())
            {
                out->layers++;
                QImage variant=renderTiledLayers(renderer,layers,bounds,i);
                if(variant==baseline)
                {
                    out->invisible++;
                    if(out->list.size()<30)
                    {
                        std::string rel=(*q->tmxPaths)[idx];
                        if(rel.compare(0,q->fireredDir->size(),*q->fireredDir)==0)
                            rel=rel.substr(q->fireredDir->size()+1);
                        out->list.push_back(rel+" / "+L->name().toStdString());
                    }
                }
            }
            i++;
        }
    }
}

void CCWriter::renderVisibilityGuard()
{
    if(writtenTmx_.empty())
        return;
    // Phase 1 (serial, main thread): load every written .tmx with libtiled.  The
    // load path is NOT thread-safe — it uses the global TilesetManager cache (so
    // each distinct tileset sheet loads exactly ONCE and is reused across maps)
    // and builds QPixmaps, which Qt only allows on the main thread.
    std::vector<std::unique_ptr<Tiled::Map> > maps;
    maps.reserve(writtenTmx_.size());
    size_t mi=0;
    while(mi<writtenTmx_.size())
    {
        Tiled::MapReader reader;
        maps.push_back(reader.readMap(QString::fromStdString(writtenTmx_[mi])));
        if(maps.back()==nullptr)
            std::cerr << "render-guard: could not load " << writtenTmx_[mi] << std::endl;
        mi++;
    }
    // Phase 2 (parallel): a render queue drained by one worker per CPU core.  Each
    // job renders one map's tile layers (all, then each hidden) and compares — the
    // rendering only READS the shared maps + cached tilesets, writing its own
    // images, so the cores run independently with no locking.
    unsigned int nthreads=std::thread::hardware_concurrency();
    if(nthreads<1)
        nthreads=1;
    if(static_cast<size_t>(nthreads)>maps.size())
        nthreads=static_cast<unsigned int>(maps.size());
    RenderGuardQueue q;
    q.maps=&maps;
    q.tmxPaths=&writtenTmx_;
    q.fireredDir=&fireredDir_;
    q.next.store(0);
    std::vector<RenderGuardResult> results(nthreads);
    std::vector<std::thread> pool;
    unsigned int t=0;
    while(t<nthreads)
    {
        pool.push_back(std::thread(renderGuardWorker,&q,&results[t]));
        t++;
    }
    t=0;
    while(t<pool.size())
    {
        pool[t].join();
        t++;
    }
    t=0;
    while(t<results.size())
    {
        renderLayers_+=results[t].layers;
        renderInvisible_+=results[t].invisible;
        size_t k=0;
        while(k<results[t].list.size() && renderInvisibleList_.size()<30)
        {
            renderInvisibleList_.push_back(results[t].list[k]);
            k++;
        }
        t++;
    }
    if(renderInvisible_==0)
        std::cout << "CCWriter GUARD render-visibility: PASS (" << renderLayers_
                  << " tile layers libtiled-rendered on " << nthreads
                  << " threads; hiding each changes the render)" << std::endl;
    else
    {
        std::cout << "CCWriter GUARD render-visibility: FAIL (" << renderInvisible_ << "/"
                  << renderLayers_ << " layers render IDENTICALLY whether shown or hidden):" << std::endl;
        size_t k=0;
        while(k<renderInvisibleList_.size()){ std::cout << "  " << renderInvisibleList_[k] << std::endl; k++; }
    }
}
// Copy the top-left 16x16 of a ripped static sprite into a transparent tile.
static QImage spriteTile16(const QImage &sprite)
{
    QImage tile(16,16,QImage::Format_ARGB32);
    tile.fill(Qt::transparent);
    int y=0;
    while(y<16 && y<sprite.height())
    {
        int x=0;
        while(x<16 && x<sprite.width())
        {
            tile.setPixel(x,y,sprite.pixel(x,y));
            x++;
        }
        y++;
    }
    return tile;
}

void CCWriter::ensureItemTileset(uint8_t graphicsId)
{
    if(!ballTile_.isNull())
        return;
    QImage ball=OverworldSprite::renderStatic(rom_,graphicsId);
    if(!ball.isNull())
        ballTile_=spriteTile16(ball);
}

void CCWriter::ensureBoulderTile()
{
    if(!boulderTile_.isNull())
        return;
    QImage boulder=OverworldSprite::renderStatic(rom_,rom_.game().boulderGfx);
    if(!boulder.isNull())
        boulderTile_=spriteTile16(boulder);
}

void CCWriter::ensureRockTile()
{
    if(!rockTile_.isNull())
        return;
    QImage rock=OverworldSprite::renderStatic(rom_,rom_.game().rockGfx);
    if(!rock.isNull())
        rockTile_=spriteTile16(rock);
}

void CCWriter::flushItemTileset()
{
    if(ballTile_.isNull() && boulderTile_.isNull() && rockTile_.isNull())
        return;
    // 3 fixed slots so the gids are stable: 0 = item ball, 1 = strength
    // boulder, 2 = breakable rock-smash rock.
    QImage sheet(48,16,QImage::Format_ARGB32);
    sheet.fill(Qt::transparent);
    QPainter p(&sheet);
    if(!ballTile_.isNull())
        p.drawImage(0,0,ballTile_);
    if(!boulderTile_.isNull())
        p.drawImage(16,0,boulderTile_);
    if(!rockTile_.isNull())
        p.drawImage(32,0,rockTile_);
    p.end();
    QDir().mkpath(QString::fromStdString(fireredDir_+"/tileset"));
    if(!sheet.save(QString::fromStdString(fireredDir_+"/tileset/items.png"),"PNG"))
    {
        std::cerr << "Cannot write " << fireredDir_ << "/tileset/items.png" << std::endl;
        writeFailed_=true;
        return;
    }
    std::ofstream tsx(fireredDir_+"/tileset/items.tsx");
    if(tsx)
    {
        tsx << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
        tsx << "<tileset name=\"items\" tilewidth=\"16\" tileheight=\"16\" tilecount=\"3\" columns=\"3\">\n";
        tsx << " <image source=\"items.png\" width=\"48\" height=\"16\"/>\n";
        tsx << "</tileset>\n";
        tsx.flush();
        if(!tsx)
        {
            std::cerr << "Cannot write " << fireredDir_ << "/tileset/items.tsx" << std::endl;
            writeFailed_=true;
        }
    }
    else
    {
        std::cerr << "Cannot write " << fireredDir_ << "/tileset/items.tsx" << std::endl;
        writeFailed_=true;
    }
}

void CCWriter::writeMap(const DecodedMap &map)
{
    uint32_t w=static_cast<uint32_t>(map.width);
    uint32_t h=static_cast<uint32_t>(map.height);
    uint32_t cells=w*h;
    // The Moving/Object OBJECTS use the shared map/invisible.tsx markers (objects
    // are added by the engine at runtime / invisible in the editor): tile 0 bot,
    // 1 rescue, 2 teleport, 3 border-offset.  Doors reference their animated tile.
    uint32_t invFirst=tilesets_.markerGid(map);
    if(invFirst==0)
    {
        std::cerr << "No tileset for map " << naming_.pathFor(map.group,map.map) << std::endl;
        writeFailed_=true;
        return;
    }
    uint32_t botGid=invFirst+0;
    uint32_t rescueGid=invFirst+1;
    uint32_t teleportGid=invFirst+2;
    uint32_t borderGid=invFirst+3;
    const uint32_t itemGid=invFirst+16; // tileset/items.tsx right after the 16 marker tiles

    // Ground items: Gen3 item balls are object-events whose whole script is the
    // finditem macro; hidden items are bg-events kind>=5 carrying the item id.
    // Both become CC "object" items — the hidden ones with visible=false but
    // the SAME ball gid (the gen2 convention), so the editor still shows them.
    struct GroundItem { int x; int y; std::string itemRef; bool visible; };
    std::vector<GroundItem> mapItems;
    // Pushable strength boulders (their own object kind, never a bot/skin).
    std::vector<std::pair<int,int> > mapBoulders;
    // Breakable rock-smash rocks -> cells of the RockSmash actionOn tile layer.
    std::vector<uint32_t> rockLayer(cells,0);
    bool anyRock=false;
    {
        const uint8_t boulderGfx=rom_.game().boulderGfx;
        const uint8_t rockGfx=rom_.game().rockGfx;
        size_t ii=0;
        while(ii<map.npcs.size())
        {
            const DecodedNpc &np=map.npcs[ii];
            ii++;
            if(np.graphicsId==boulderGfx && np.x>=0 && np.y>=0 &&
               static_cast<uint32_t>(np.x)<w && static_cast<uint32_t>(np.y)<h)
            {
                ensureBoulderTile();
                if(!boulderTile_.isNull())
                    mapBoulders.push_back(std::pair<int,int>(np.x,np.y));
            }
            else if(np.graphicsId==rockGfx && np.x>=0 && np.y>=0 &&
                    static_cast<uint32_t>(np.x)<w && static_cast<uint32_t>(np.y)<h)
            {
                ensureRockTile();
                if(!rockTile_.isNull())
                {
                    rockLayer[static_cast<uint32_t>(np.x)+static_cast<uint32_t>(np.y)*w]=itemGid+2;
                    anyRock=true;
                }
            }
            else
            {
                const int it=Gen3Script::findItemOf(rom_,np.scriptPtr);
                if(it>0 && np.x>=0 && np.y>=0 &&
                   static_cast<uint32_t>(np.x)<w && static_cast<uint32_t>(np.y)<h)
                {
                    bool byName=false;
                    const std::string ref=itemRefOf(it,&byName);
                    if(ref.empty())
                        itemsDropped_++; // not even a name for this id
                    else
                    {
                        if(byName)
                            itemsByName_++;
                        GroundItem gi;
                        gi.x=np.x;
                        gi.y=np.y;
                        gi.itemRef=ref;
                        gi.visible=true;
                        mapItems.push_back(gi);
                        ensureItemTileset(np.graphicsId);
                    }
                }
            }
        }
        ii=0;
        while(ii<map.signs.size())
        {
            const DecodedSign &sg=map.signs[ii];
            ii++;
            // kind 7 = BG_EVENT_HIDDEN_ITEM exactly (8 = RSE secret base,
            // whose data field is NOT an item id)
            if(sg.kind==7 && sg.itemId>0 && sg.x>=0 && sg.y>=0 &&
               static_cast<uint32_t>(sg.x)<w && static_cast<uint32_t>(sg.y)<h)
            {
                bool byName=false;
                const std::string ref=itemRefOf(sg.itemId,&byName);
                if(ref.empty())
                    itemsDropped_++;
                else
                {
                    if(byName)
                        itemsByName_++;
                    GroundItem gi;
                    gi.x=sg.x;
                    gi.y=sg.y;
                    gi.itemRef=ref;
                    gi.visible=false;
                    mapItems.push_back(gi);
                }
            }
        }
    }

    // Build the layers.
    std::vector<uint32_t> walkable(cells,0);
    std::vector<uint32_t> walkbehind(cells,0);
    bool anyOver=false;
    std::vector<uint32_t> collisions(cells,0);
    std::vector<uint32_t> collisions2(cells,0); // 2nd Collisions: the over of a
                                                // collidable cell (superposed below player)
    std::vector<uint32_t> grass(cells,0);
    // Berry-tree soft-soil patches -> the engine's plantable Dirt layer.
    std::vector<uint32_t> dirt(cells,0);
    std::unordered_set<uint32_t> berryCells;
    {
        const uint8_t berryGfx=rom_.game().berryGfx;
        if(berryGfx!=0xFF)
        {
            size_t bi2=0;
            while(bi2<map.npcs.size())
            {
                const DecodedNpc &np=map.npcs[bi2];
                if(np.graphicsId==berryGfx && np.x>=0 && np.y>=0 &&
                   static_cast<uint32_t>(np.x)<w && static_cast<uint32_t>(np.y)<h)
                    berryCells.insert(static_cast<uint32_t>(np.x)+static_cast<uint32_t>(np.y)*w);
                bi2++;
            }
        }
    }
    std::vector<uint32_t> water(cells,0);
    std::vector<uint32_t> ledgeUp(cells,0);
    std::vector<uint32_t> ledgeDown(cells,0);
    std::vector<uint32_t> ledgeLeft(cells,0);
    std::vector<uint32_t> ledgeRight(cells,0);
    // anyLedge is the OR of all four directions; the layerVisibilityGuard takes it.
    // Per-direction / per-layer emission is decided later from the actual layer
    // content (layerHasTile), so a direction with no cell never writes an empty
    // LedgesLeft/Right layer — that is the single source of truth for "0 tiles".
    bool anyGrass=false,anyWater=false,anyLedge=false;

    // DISJOINT real-tile layers (no generated markers): every cell's REAL
    // below-player tile (groundGid) goes to EXACTLY ONE layer chosen by its
    // behaviour, so hiding any layer in Tiled removes its cells (visible change).
    // The above-player over-tile (overGid) goes to WalkBehind ONLY for cells the
    // player can stand on; for a COLLIDABLE cell the player is never there, so its
    // over stays BELOW the player, superposed on a 2nd "Collisions" layer (the
    // engine OR-merges the Collisions layers for blocking, so a 2nd one is free
    // superposition, NOT an extra tile above the player — that wrongly hid the
    // player behind whole building/tree bodies).  Walkable stays EMPTY at feature
    // cells (water/grass/ledge/collision): the engine still makes water/grass/lava
    // passable via the layer's walkOn monsterCollision (map/layers.xml), collisions
    // block (254), ledges 250-253.  (CatchChallenger re-orders tile layers at load,
    // so this must NOT depend on layer order — disjoint + OR-merge do not.)
    std::vector<uint32_t> lights(cells,0);// the lava, seen as light at night and in caves
    uint32_t lavaCells=0;
    std::map<uint16_t,bool> lavaMetatiles;
    uint32_t c=0;
    while(c<cells)
    {
        uint16_t block=map.blockAt(rom_,c%static_cast<uint32_t>(map.width),c/static_cast<uint32_t>(map.width));
        uint16_t metatile=block & 0x3FF;
        uint8_t collisionBits=static_cast<uint8_t>((block>>10) & 0x3);
        uint32_t g=tilesets_.groundGid(map,static_cast<int>(c%map.width),static_cast<int>(c/map.width));
        uint32_t og=tilesets_.overGid(map,metatile);
        if(lavaMetatiles.find(metatile)==lavaMetatiles.cend())
            lavaMetatiles[metatile]=map.mapType!=8 && tilesets_.isLava(map,metatile);
        if(lavaMetatiles.at(metatile))
        {
            lights[c]=g;
            lavaCells++;
        }

        uint16_t beh=tilesets_.behavior(map,metatile);
        Terrain t=decoder_.terrain(beh);
        bool onCollisions=false;
        // Berry-tree soil FIRST: in the ROM the cell is collidable (the tree
        // blocks at map level), but the engine's plantable Dirt cell must be
        // walkable — the plot replaces the tree.
        if(berryCells.find(c)!=berryCells.cend())
        {
            dirt[c]=g;
        }
        else if(t==Terrain::Water)
        {
            water[c]=g; anyWater=true;
        }
        else if(t==Terrain::LedgeUp)
        {
            ledgeUp[c]=g; anyLedge=true;
        }
        else if(t==Terrain::LedgeDown)
        {
            ledgeDown[c]=g; anyLedge=true;
        }
        else if(t==Terrain::LedgeLeft)
        {
            ledgeLeft[c]=g; anyLedge=true;
        }
        else if(t==Terrain::LedgeRight)
        {
            ledgeRight[c]=g; anyLedge=true;
        }
        else if(t==Terrain::Grass)
        {
            grass[c]=g; anyGrass=true;
        }
        else if(collisionBits!=0)
        {
            collisions[c]=g; onCollisions=true;
        }
        else
        {
            walkable[c]=g;
        }
        if(og!=0)
        {
            if(onCollisions)
            {
                collisions2[c]=og;
            }
            else
            {
                walkbehind[c]=og; anyOver=true;
            }
        }
        c++;
    }

    // Assemble the file at its hierarchy path.
    std::string myPath=naming_.pathFor(map.group,map.map);
    if(myPath.empty())
        myPath=rom_.game().region+"/misc/g"+std::to_string(map.group)+"-m"+std::to_string(map.map);
    layerVisibilityGuard(map,walkable,grass,anyGrass,water,anyWater,
                         ledgeUp,ledgeDown,ledgeLeft,ledgeRight,anyLedge,
                         collisions,walkbehind,anyOver);
    std::string path=fireredDir_+"/"+myPath+".tmx";
    std::string::size_type slash=path.find_last_of('/');
    QDir().mkpath(QString::fromStdString(path.substr(0,slash)));
    // "../" per directory level back to the region root (where tileset/ lives).
    int depth=0;
    std::string::size_type di=0;
    while(di<myPath.size())
    {
        if(myPath[di]=='/')
            depth++;
        di++;
    }
    std::string tsPre;
    while(depth>0)
    {
        tsPre+="../";
        depth--;
    }
    tsPre+="tileset/";

    std::ofstream out(path);
    if(!out)
    {
        std::cerr << "Cannot write map: " << path << std::endl;
        writeFailed_=true;
        return;
    }

    int nextObjectId=1;

    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    out << "<map version=\"1.10\" tiledversion=\"1.11.0\" orientation=\"orthogonal\" renderorder=\"right-down\" width=\""
        << w << "\" height=\"" << h << "\" tilewidth=\"16\" tileheight=\"16\" infinite=\"0\">\n";
    // Per-map background music as a MAP-LEVEL <property>: this is what the client
    // actually reads (MapVisualiserPlayer::currentBackgroundsound() ->
    // tiledMap->properties()["backgroundsound"]).  Value is label-root-relative
    // ("music/<name>.<ext>") because it is resolved as datapackPathMain()+value.
    // Must precede <tileset>/<layer> per the Tiled child order.
    if(map.music!=0 && map.music!=0xFFFF)
        out << " <properties>\n  <property name=\"backgroundsound\" value=\"music/"
            << musicFileBase(map.music) << ".opus\"/>\n </properties>\n";
    std::vector<std::pair<uint32_t,std::string> > refs=tilesets_.tilesetRefs(map);
    size_t ri=0;
    while(ri<refs.size())
    {
        out << " <tileset firstgid=\"" << refs[ri].first << "\" source=\"" << tsPre << refs[ri].second << ".tsx\"/>\n";
        ri++;
    }
    // Shared map/invisible.tsx (engine object markers — teleporter/bot/etc, things
    // invisible in the Tiled editor because CatchChallenger adds them at runtime).
    // Referenced READ-ONLY; the converter never writes outside map/main/<label>/.
    std::string invRel=tsPre.substr(0,tsPre.size()>=8 ? tsPre.size()-8 : 0)+"../../invisible.tsx";
    out << " <tileset firstgid=\"" << invFirst << "\" source=\"" << invRel << "\"/>\n";
    if((!mapItems.empty() && !ballTile_.isNull()) || !mapBoulders.empty() || anyRock)
        out << " <tileset firstgid=\"" << itemGid << "\" source=\"" << tsPre << "items.tsx\"/>\n";

    // Walkable is the canonical base layer and is ALWAYS emitted, even when empty
    // (all-water sea maps): the engine's teleporter/bot/item "force walkable"
    // post-processing runs only when the Walkable layer is present (Map_loaderMain
    // gates it on Walkable.size()>0).  Every OTHER tile layer is emitted ONLY when
    // it actually holds a tile — an all-zero layer renders nothing, so the engine
    // and both visibility guards already skip it; writing it just bloats the .tmx
    // (e.g. an unused LedgesLeft, or a Collisions layer on a collision-less sea map).
    int layerId=1;
    emitTileLayer(out,layerId,"Walkable",w,h,encodeLayer(walkable));
    if(layerHasTile(grass))
        emitTileLayer(out,layerId,"Grass",w,h,encodeLayer(grass));
    if(layerHasTile(dirt))
        emitTileLayer(out,layerId,"Dirt",w,h,encodeLayer(dirt));
    if(layerHasTile(water))
        emitTileLayer(out,layerId,"Water",w,h,encodeLayer(water));
    // Each ledge direction is emitted ONLY when it actually has tiles (a typical
    // town has no ledges at all; a route may have only one or two directions).
    // The direction is the Gen3 jump behaviour (0x38 east/0x39 west/0x3A north/
    // 0x3B south) mapped to the matching CatchChallenger ledge layer, which the
    // engine turns into a one-way pass (250 left/251 right/252 up/253 down): a
    // LedgesRight cell lets the player step right onto/over it and blocks a left
    // move as a collision — see MoveOnTheMap::isWalkableWithDirection.
    if(layerHasTile(ledgeUp))
        emitTileLayer(out,layerId,"LedgesUp",w,h,encodeLayer(ledgeUp));
    if(layerHasTile(ledgeDown))
        emitTileLayer(out,layerId,"LedgesDown",w,h,encodeLayer(ledgeDown));
    if(layerHasTile(ledgeLeft))
        emitTileLayer(out,layerId,"LedgesLeft",w,h,encodeLayer(ledgeLeft));
    if(layerHasTile(ledgeRight))
        emitTileLayer(out,layerId,"LedgesRight",w,h,encodeLayer(ledgeRight));
    // First "Collisions" layer: the below-player tiles of collidable cells.  Omit
    // it when the map has none (an open-sea map is all Water) — an absent and an
    // all-zero Collisions layer are identical to the engine (CollisionsBin stays
    // unused), so skipping the empty one only avoids the dead layer.
    if(layerHasTile(collisions))
        emitTileLayer(out,layerId,"Collisions",w,h,encodeLayer(collisions));
    // 2nd "Collisions" layer: the over-tiles of collidable cells, superposed on the
    // first.  The engine OR-merges layers named "Collisions" for blocking, so this
    // is purely visual stacking (the full building/tree renders BELOW the player);
    // it does not lift those tiles above the player like WalkBehind would.
    if(layerHasTile(collisions2))
        emitTileLayer(out,layerId,"Collisions",w,h,encodeLayer(collisions2));
    // WalkBehind holds the lifted overlay tiles and must be the last tile layer:
    // the client inserts the player sprite just before it, so these draw above
    // the player (tree tops, roofs, ...) — but ONLY for player-reachable cells.
    if(layerHasTile(walkbehind))
        emitTileLayer(out,layerId,"WalkBehind",w,h,encodeLayer(walkbehind));
    // Breakable rocks (real ripped rock tile over the walkable ground): the
    // layers.xml RockSmash actionOn entry binds them to the <rockSmash> wild
    // list.  The cell stays walkable — a permanent collision would seal the
    // Gen3 corridors that expect the rock to be smashed through.
    if(anyRock)
        emitTileLayer(out,layerId,"RockSmash",w,h,encodeLayer(rockLayer));
    // A few red cells are a roof or a carpet, lava is a surface.
    if(lavaCells>=12)
        emitTileLayer(out,layerId,"Lights",w,h,encodeLayer(lights),false);

    // Moving group: warps -> door, connections -> border-*.
    out << " <objectgroup id=\"100\" name=\"Moving\">\n";
    size_t wi=0;
    while(wi<map.warps.size())
    {
        const DecodedWarp &warp=map.warps[wi];
        const DecodedMap *dest=decoder_.find(warp.destGroup,warp.destMap);
        // A warp whose SOURCE is outside the map grid is unusable (RSE has a
        // few, e.g. the Slateport ferry pads at x==width): the loader would
        // drop the object with a warning, so skip it cleanly here.
        if(dest!=nullptr && dest->width>0 && warp.x<w && warp.y<h)
        {
            // Destination resolved by Decoder::finalizeMaps (split-safe: the
            // dest map's own warp indices are meaningless after a chunk split).
            // Clamp into the destination grid: a handful of ROM warps point a
            // tile past the edge (or at a 1x1 dummy layout) and the engine
            // rejects an out-of-range target ("tp is out of range").
            uint8_t tx=warp.destX;
            uint8_t ty=warp.destY;
            if(tx>=dest->width) tx=static_cast<uint8_t>(dest->width-1);
            if(ty>=dest->height) ty=static_cast<uint8_t>(dest->height-1);
            int px=static_cast<int>(warp.x)*16;
            int py=(static_cast<int>(warp.y)+1)*16;
            // Classify the warp from the behaviour of the metatile it sits on:
            // building doors stay "door", arrow/edge tiles become "teleport on
            // push", plain step-on pads become "teleport on it".  All three use
            // the same map/x/y target properties in CatchChallenger.
            // "teleport on push"/"teleport on it" use invisible.tsx tile 2; a
            // real door references its own animated door tile (or the client
            // deletes it for lacking an animation).
            uint16_t wmeta=static_cast<uint16_t>(map.blockAt(rom_,warp.x,warp.y) & 0x3FF);
            uint16_t wbeh=tilesets_.behavior(map,wmeta);
            std::string warpKind=decoder_.warpType(wbeh);
            uint32_t warpGid=teleportGid;
            if(warpKind=="door")
            {
                uint32_t dg=tilesets_.doorGid(map,wmeta);
                if(dg!=0)
                    warpGid=dg;
                else
                    warpKind="teleport on it"; // no anim tile -> keep the warp alive
            }
            out << "  <object id=\"" << nextObjectId++ << "\" type=\"" << warpKind << "\" gid=\"" << warpGid
                << "\" x=\"" << px << "\" y=\"" << py << "\" width=\"16\" height=\"16\">\n";
            out << "   <properties>\n";
            out << "    <property name=\"map\" value=\"" << relPath(myPath,naming_.pathFor(dest->group,dest->map)) << "\"/>\n";
            out << "    <property name=\"x\" value=\"" << static_cast<int>(tx) << "\"/>\n";
            out << "    <property name=\"y\" value=\"" << static_cast<int>(ty) << "\"/>\n";
            out << "   </properties>\n  </object>\n";
        }
        wi++;
    }
    size_t ci=0;
    while(ci<map.connections.size())
    {
        const DecodedConnection &conn=map.connections[ci];
        const DecodedMap *dest=decoder_.find(conn.destGroup,conn.destMap);
        if(dest!=nullptr && dest->width>0 && conn.direction>=1 && conn.direction<=4)
        {
            // A border object marks one map edge and carries the alignment in
            // its position: CC reads object_x (top/bottom) or object_y
            // (left/right) as the offset.  Centre it on the edge and add the
            // connection's shift: offset = (thisDim+neighbourDim)/4 + halfO.
            // The /4 term is shared by both maps so it cancels in CC's
            // difference-based alignment, leaving exactly the Gen3 offset; for an
            // aligned same-width pair this lands on the edge centre (like gen2).
            std::string type;
            int O=conn.offset;
            int thisDim=0,neighDim=0,tx=0,ty=0;
            bool horizontal=false; // offset runs along X (top/bottom)
            if(conn.direction==1)      { type="border-bottom"; horizontal=true; thisDim=static_cast<int>(w); neighDim=dest->width;  ty=static_cast<int>(h)-1; }
            else if(conn.direction==2) { type="border-top";    horizontal=true; thisDim=static_cast<int>(w); neighDim=dest->width;  ty=0; }
            else if(conn.direction==3) { type="border-left";   thisDim=static_cast<int>(h); neighDim=dest->height; tx=0; }
            else                       { type="border-right";  thisDim=static_cast<int>(h); neighDim=dest->height; tx=static_cast<int>(w)-1; }
            int halfO=(O>=0) ? (O+1)/2 : -((-O)/2);
            int ov=(thisDim+neighDim)/4+halfO;
            // The marker must stay INSIDE this map (the loader drops an object
            // past the edge: "Object out of the map") AND the mirrored marker
            // (ov-O) inside the neighbour, so alignment difference stays = O.
            // Clamping into the shared validity interval is symmetric: both
            // maps compute the same interval shifted by O, and clamp commutes
            // with the shift — the pair difference survives.
            {
                int lo=(O>0)?O:0;
                int hi=thisDim-1;
                if(neighDim-1+O<hi)
                    hi=neighDim-1+O;
                if(lo<=hi)
                {
                    if(ov<lo) ov=lo;
                    if(ov>hi) ov=hi;
                }
            }
            if(ov<0)
                ov=0;
            if(ov>thisDim-1)
                ov=thisDim-1;
            if(horizontal)
                tx=ov;
            else
                ty=ov;
            int px=tx*16;
            int py=(ty+1)*16;
            out << "  <object id=\"" << nextObjectId++ << "\" type=\"" << type << "\" gid=\"" << borderGid
                << "\" x=\"" << px << "\" y=\"" << py << "\" width=\"16\" height=\"16\">\n";
            out << "   <properties>\n";
            out << "    <property name=\"map\" value=\"" << relPath(myPath,naming_.pathFor(dest->group,dest->map)) << "\"/>\n";
            out << "   </properties>\n  </object>\n";
        }
        ci++;
    }
    // Rescue point (respawn): the ROM's REAL heal location when the map has
    // one; else the walkable tile nearest the centre of each town/city (the
    // heal-map door isn't reliably identifiable without the table).
    const std::pair<int,int> *heal=decoder_.healSpot(map.group,map.origMap);
    if(heal!=nullptr && static_cast<uint32_t>(heal->first)<w && static_cast<uint32_t>(heal->second)<h)
        out << "  <object id=\"" << nextObjectId++ << "\" type=\"rescue\" gid=\"" << rescueGid
            << "\" x=\"" << heal->first*16 << "\" y=\"" << (heal->second+1)*16 << "\" width=\"16\" height=\"16\"/>\n";
    else if(map.mapType==1 || map.mapType==2)
    {
        int bestx=-1,besty=-1;
        uint32_t bestd=0xFFFFFFFFu;
        uint32_t cx0=w/2,cy0=h/2;
        uint32_t y=0;
        while(y<h)
        {
            uint32_t x=0;
            while(x<w)
            {
                uint16_t block=map.blockAt(rom_,x,y);
                if(((block>>10)&0x3)==0)
                {
                    uint32_t dx=(x>cx0)?x-cx0:cx0-x;
                    uint32_t dy=(y>cy0)?y-cy0:cy0-y;
                    uint32_t d=dx*dx+dy*dy;
                    if(d<bestd)
                    {
                        bestd=d;
                        bestx=static_cast<int>(x);
                        besty=static_cast<int>(y);
                    }
                }
                x++;
            }
            y++;
        }
        if(bestx>=0)
            out << "  <object id=\"" << nextObjectId++ << "\" type=\"rescue\" gid=\"" << rescueGid
                << "\" x=\"" << bestx*16 << "\" y=\"" << (besty+1)*16 << "\" width=\"16\" height=\"16\"/>\n";
    }
    out << " </objectgroup>\n";

    // Object group: bots = skinned NPCs + skinless script signs.  Every object
    // here has a matching <bot id> definition in the companion .xml.
    out << " <objectgroup id=\"101\" name=\"Object\">\n";
    std::vector<MapBot> bots=collectBots(map);
    size_t bi=0;
    while(bi<bots.size())
    {
        const MapBot &b=bots[bi];
        int px=b.x*16;
        int py=(b.y+1)*16;
        out << "  <object id=\"" << nextObjectId++ << "\" type=\"bot\" gid=\"" << botGid
            << "\" x=\"" << px << "\" y=\"" << py << "\" width=\"16\" height=\"16\">\n";
        out << "   <properties>\n";
        out << "    <property name=\"id\" type=\"int\" value=\"" << b.id << "\"/>\n";
        // A skinless sign carries no skin (CatchChallenger renders it as an
        // invisible text bot); a real NPC carries its resolved skin + facing.
        if(!b.skin.empty())
        {
            out << "    <property name=\"lookAt\" value=\"" << lookAtOf(b.movementType) << "\"/>\n";
            out << "    <property name=\"skin\" value=\"" << b.skin << "\"/>\n";
        }
        out << "   </properties>\n  </object>\n";
        bi++;
    }
    // Ground/hidden items (gen2 convention: type "object", the ball gid, an
    // "item" int property; hidden ones add visible=false).
    {
        size_t ii=0;
        while(ii<mapItems.size())
        {
            const GroundItem &gi=mapItems[ii];
            ii++;
            out << "  <object id=\"" << nextObjectId++ << "\" type=\"object\"";
            if(!ballTile_.isNull())
                out << " gid=\"" << itemGid << "\"";
            out << " x=\"" << gi.x*16 << "\" y=\"" << (gi.y+1)*16 << "\" width=\"16\" height=\"16\">\n";
            out << "   <properties>\n";
            const bool numeric=!gi.itemRef.empty() &&
                gi.itemRef.find_first_not_of("0123456789")==std::string::npos;
            if(numeric)
                out << "    <property name=\"item\" type=\"int\" value=\"" << gi.itemRef << "\"/>\n";
            else
                out << "    <property name=\"item\" value=\"" << gi.itemRef << "\"/>\n";
            if(!gi.visible)
                out << "    <property name=\"visible\" type=\"bool\" value=\"false\"/>\n";
            out << "   </properties>\n  </object>\n";
            itemsTotal_++;
        }
    }
    // Strength boulders: the real ripped boulder tile at items.png slot 1;
    // the engine knows the type (Map_loaderMain "StrengthBoulder", no-op today).
    {
        size_t bb=0;
        while(bb<mapBoulders.size())
        {
            out << "  <object id=\"" << nextObjectId++ << "\" type=\"StrengthBoulder\""
                << " gid=\"" << itemGid+1 << "\""
                << " x=\"" << mapBoulders[bb].first*16 << "\" y=\"" << (mapBoulders[bb].second+1)*16
                << "\" width=\"16\" height=\"16\"/>\n";
            bouldersTotal_++;
            bb++;
        }
    }
    out << " </objectgroup>\n";

    out << "</map>\n";
    out.close();
    // record for the render-based visibility guard (run after all maps written).
    writtenTmx_.push_back(path);
}

void CCWriter::writeInformations()
{
    std::string label=rom_.game().label;
    std::string display=label;
    if(!display.empty())
        display[0]=static_cast<char>(std::toupper(static_cast<unsigned char>(display[0])));
    std::string path=fireredDir_+"/informations.xml";
    std::ofstream out(path);
    if(!out)
    {
        std::cerr << "Cannot write " << path << std::endl;
        writeFailed_=true;
        return;
    }
    out << "<?xml version='1.0'?>\n";
    out << "<informations color=\"#4FD9FF\">\n";
    out << " <name>" << display << "</name>\n";
    char initial=display.empty() ? 'F' : display[0];
    out << " <initial>" << initial << "</initial>\n";
    out << "</informations>\n";
}

void CCWriter::writeStart()
{
    // The ROM's real start: the FIRST heal/respawn table entry is the game's
    // home town — spawn there when the table was found and the spot is sane.
    {
        uint8_t hg=0,hm=0;
        int hx=0,hy=0;
        if(decoder_.firstHealSpot(&hg,&hm,&hx,&hy))
        {
            const DecodedMap *home=decoder_.find(hg,hm);
            if(home!=nullptr && hx<home->width && hy<home->height &&
               ((home->blockAt(rom_,static_cast<uint32_t>(hx),static_cast<uint32_t>(hy))>>10)&0x3)==0)
            {
                std::string path=fireredDir_+"/start.xml";
                std::ofstream out(path);
                if(!out)
                {
                    std::cerr << "Cannot write " << path << std::endl;
                    writeFailed_=true;
                    return;
                }
                out << "<profile>\n";
                out << " <start id=\"normal\">\n";
                out << "  <map file=\"" << naming_.pathFor(home->group,home->map) << "\" x=\"" << hx << "\" y=\"" << hy << "\" />\n";
                out << " </start>\n";
                out << "</profile>\n";
                return;
            }
        }
    }
    // Fallback: choose a sizeable map and a guaranteed-walkable tile near its centre.
    const std::vector<DecodedMap> &maps=decoder_.maps();
    const DecodedMap *startMap=nullptr;
    size_t i=0;
    while(i<maps.size())
    {
        if(maps[i].width>=10 && maps[i].height>=10)
        {
            startMap=&maps[i];
            break;
        }
        i++;
    }
    if(startMap==nullptr && !maps.empty())
        startMap=&maps[0];
    if(startMap==nullptr)
        return;
    uint32_t w=static_cast<uint32_t>(startMap->width);
    uint32_t h=static_cast<uint32_t>(startMap->height);
    uint32_t sx=w/2;
    uint32_t sy=h/2;
    // Nearest-centre collision-free cell (same pattern as the rescue point),
    // skipping behaviour-driven terrain (water/grass/ledges are collision 0 in
    // Gen3 but are bad spawn cells).
    uint32_t bestd=0xFFFFFFFFu;
    uint32_t cy=0;
    while(cy<h)
    {
        uint32_t cx=0;
        while(cx<w)
        {
            uint16_t block=startMap->blockAt(rom_,cx,cy);
            uint8_t collisionBits=static_cast<uint8_t>((block>>10) & 0x3);
            if(collisionBits==0 &&
               decoder_.terrain(tilesets_.behavior(*startMap,static_cast<uint16_t>(block&0x3FF)))==Terrain::Normal)
            {
                uint32_t dx=(cx>w/2)?cx-w/2:w/2-cx;
                uint32_t dy=(cy>h/2)?cy-h/2:h/2-cy;
                uint32_t d=dx*dx+dy*dy;
                if(d<bestd)
                {
                    bestd=d;
                    sx=cx;
                    sy=cy;
                }
            }
            cx++;
        }
        cy++;
    }
    std::string path=fireredDir_+"/start.xml";
    std::ofstream out(path);
    if(!out)
    {
        std::cerr << "Cannot write " << path << std::endl;
        writeFailed_=true;
        return;
    }
    out << "<profile>\n";
    out << " <start id=\"normal\">\n";
    out << "  <map file=\"" << naming_.pathFor(startMap->group,startMap->map) << "\" x=\"" << sx << "\" y=\"" << sy << "\" />\n";
    out << " </start>\n";
    out << "</profile>\n";
}

void CCWriter::writeZones()
{
    std::string dir=fireredDir_+"/zone";
    QDir().mkpath(QString::fromStdString(dir));
    const std::vector<std::pair<std::string,std::string> > &zones=naming_.zones();
    std::unordered_set<std::string> done;
    size_t i=0;
    while(i<zones.size())
    {
        const std::string &slug=zones[i].first;
        if(done.find(slug)==done.cend())
        {
            done.insert(slug);
            std::ofstream out(dir+"/"+slug+".xml");
            if(out)
            {
                out << "<zone>\n";
                out << " <name>" << zones[i].second << "</name>\n";
                out << "</zone>\n";
            }
            else
            {
                std::cerr << "Cannot write " << dir << "/" << slug << ".xml" << std::endl;
                writeFailed_=true;
            }
        }
        i++;
    }
}

// Aggregate a per-slot wild list by species (sum slot weight -> luck, widen the
// level range) and emit a <grass>/<water> element.
static void emitWildList(std::ostream &out, const char *tag, const std::vector<WildSlot> &slotList)
{
    std::vector<std::string> order;
    std::unordered_map<std::string,int> luck,minL,maxL;
    size_t s=0;
    while(s<slotList.size())
    {
        const WildSlot &sl=slotList[s];
        if(!sl.species.empty())
        {
            if(luck.find(sl.species)==luck.cend())
            {
                order.push_back(sl.species);
                luck[sl.species]=0;
                minL[sl.species]=sl.minLevel;
                maxL[sl.species]=sl.maxLevel;
            }
            luck[sl.species]+=sl.weight;
            if(sl.minLevel<minL[sl.species]) minL[sl.species]=sl.minLevel;
            if(sl.maxLevel>maxL[sl.species]) maxL[sl.species]=sl.maxLevel;
        }
        s++;
    }
    if(order.empty())
        return;
    // The engine REJECTS a list whose luck does not sum to exactly 100
    // (FightLoader "total luck is not egal to 100").  Slots with an empty
    // species are skipped above, so the slot weights may no longer reach 100:
    // rescale proportionally (min 1) and put the rounding remainder on the
    // biggest entry.
    {
        int total=0;
        size_t k=0;
        while(k<order.size()) { total+=luck[order[k]]; k++; }
        if(total!=100 && total>0)
        {
            int newTotal=0;
            size_t maxIdx=0;
            k=0;
            while(k<order.size())
            {
                int l=(luck[order[k]]*100+total/2)/total;
                if(l<1) l=1;
                luck[order[k]]=l;
                newTotal+=l;
                if(l>luck[order[maxIdx]]) maxIdx=k;
                k++;
            }
            luck[order[maxIdx]]+=100-newTotal;
        }
    }
    out << " <" << tag << ">\n";
    size_t k=0;
    while(k<order.size())
    {
        const std::string &sp=order[k];
        out << "  <monster id=\"" << sp << "\" luck=\"" << luck[sp] << "\" ";
        if(minL[sp]==maxL[sp])
            out << "level=\"" << minL[sp] << "\"";
        else
            out << "minLevel=\"" << minL[sp] << "\" maxLevel=\"" << maxL[sp] << "\"";
        out << "/>\n";
        k++;
    }
    out << " </" << tag << ">\n";
}

// Read a whole text file; sets *exists=false when it cannot be opened.
static std::string readWholeFile(const std::string &path, bool *exists)
{
    std::ifstream in(path,std::ios::binary);
    if(!in)
    {
        if(exists!=nullptr) *exists=false;
        return std::string();
    }
    if(exists!=nullptr) *exists=true;
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// Extract the "<tag>...</tag>" block from xml text, or "" when absent.  "<water>"
// won't match "<waterOldRod>" (the trailing '>' differs), so plain tags are safe.
static std::string extractSection(const std::string &xml, const char *tag)
{
    std::string open=std::string("<")+tag+">";
    std::string close=std::string("</")+tag+">";
    size_t a=xml.find(open);
    if(a==std::string::npos)
        return std::string();
    size_t b=xml.find(close,a);
    if(b==std::string::npos)
        return std::string();
    return xml.substr(a,b+close.size()-a);
}

// Whitespace-stripped content key, so indentation differences never count as a diff.
static std::string stripWs(const std::string &s)
{
    std::string out;
    out.reserve(s.size());
    size_t i=0;
    while(i<s.size())
    {
        char c=s[i];
        if(c!=' ' && c!='\t' && c!='\n' && c!='\r')
            out.push_back(c);
        i++;
    }
    return out;
}

bool CCWriter::writeSubOverlay(const std::string &mainDir)
{
    const std::string &sub=rom_.game().subCode;
    std::string display=sub;
    if(!display.empty())
        display[0]=static_cast<char>(std::toupper(static_cast<unsigned char>(display[0])));
    // Sub informations.xml — the overlay's own display identity (its own name,
    // initial, colour), matching map/main/test/sub/smallchange/informations.xml.
    QDir().mkpath(QString::fromStdString(fireredDir_));
    {
        std::ofstream out(fireredDir_+"/informations.xml");
        if(out)
        {
            out << "<?xml version='1.0'?>\n";
            out << "<informations color=\"#FF8000\">\n";
            out << " <name>" << display << "</name>\n";
            out << " <initial>" << (display.empty()?'S':display[0]) << "</initial>\n";
            out << "</informations>\n";
        }
    }

    const std::vector<DecodedMap> &maps=decoder_.maps();
    int changed=0, shared=0, missing=0;
    size_t i=0;
    while(i<maps.size())
    {
        const DecodedMap &map=maps[i];
        const std::string &P=naming_.pathFor(map.group,map.map);
        if(P.empty())
        {
            i++;
            continue;
        }
        // The sibling's own wild blocks, produced by the SAME emitter as the main
        // run — so an unchanged encounter list is byte-identical to the main file.
        std::ostringstream gs,ws,fo,fg,fs,rk;
        const WildSet *wild=wild_.find(map.group,map.origMap);
        if(wild!=nullptr)
        {
            emitWildList(gs,"grass",wild->land);
            emitWildList(ws,"water",wild->water);
            emitWildList(fo,"waterOldRod",wild->rodOld);
            emitWildList(fg,"waterGoodRod",wild->rodGood);
            emitWildList(fs,"waterSuperRod",wild->rodSuper);
            emitWildList(rk,"rockSmash",wild->rock);
        }
        const std::string sibGrass=gs.str();
        const std::string sibWater=ws.str();
        const std::string sibOld=fo.str();
        const std::string sibGood=fg.str();
        const std::string sibSuper=fs.str();
        const std::string sibRock=rk.str();
        // The main's version of this map: geometry is shared, so we only ever need
        // to override wild data.  If the main has no such map, this is a
        // sibling-exclusive map (e.g. Emerald's Battle Frontier) -> not part of a
        // wild-only overlay, skip it.
        bool exists=false;
        const std::string mainText=readWholeFile(mainDir+"/"+P+".xml",&exists);
        if(!exists)
        {
            missing++;
            i++;
            continue;
        }
        const std::string mainGrass=extractSection(mainText,"grass");
        const std::string mainWater=extractSection(mainText,"water");
        const std::string mainOld=extractSection(mainText,"waterOldRod");
        const std::string mainGood=extractSection(mainText,"waterGoodRod");
        const std::string mainSuper=extractSection(mainText,"waterSuperRod");
        const std::string mainRock=extractSection(mainText,"rockSmash");
        const bool emitG=(!sibGrass.empty()) && (stripWs(sibGrass)!=stripWs(mainGrass));
        const bool emitW=(!sibWater.empty()) && (stripWs(sibWater)!=stripWs(mainWater));
        const bool emitO=(!sibOld.empty()) && (stripWs(sibOld)!=stripWs(mainOld));
        const bool emitR=(!sibGood.empty()) && (stripWs(sibGood)!=stripWs(mainGood));
        const bool emitS=(!sibSuper.empty()) && (stripWs(sibSuper)!=stripWs(mainSuper));
        const bool emitK=(!sibRock.empty()) && (stripWs(sibRock)!=stripWs(mainRock));
        if(!emitG && !emitW && !emitO && !emitR && !emitS && !emitK)
        {
            shared++;
            i++;
            continue;
        }
        const std::string outFile=fireredDir_+"/"+P+".xml";
        const std::string outDir=outFile.substr(0,outFile.find_last_of('/'));
        QDir().mkpath(QString::fromStdString(outDir));
        std::ofstream out(outFile);
        if(out)
        {
            // Partial map xml: only the changed wild sections.  The engine keeps
            // the main's geometry + every section we DON'T override.
            out << "<map>\n";
            if(emitG) out << sibGrass;
            if(emitW) out << sibWater;
            if(emitO) out << sibOld;
            if(emitR) out << sibGood;
            if(emitS) out << sibSuper;
            if(emitK) out << sibRock;
            out << "</map>\n";
            changed++;
        }
        i++;
    }
    std::cout << "CCWriter sub-overlay '" << rom_.game().mainCode << "/sub/" << sub << "': "
              << changed << " map(s) with changed wild encounters, "
              << shared << " identical (shared from main), "
              << missing << " sibling-only (skipped); wrote to " << fireredDir_ << std::endl;
    return true;
}

// Companion <mapbase>.xml: the functional structure (type/zone/name) plus the
// wild-encounter data.  Bot/trainer dialogue is intentionally not transcribed.
void CCWriter::writeMapXml(const DecodedMap &map)
{
    std::string myPath=naming_.pathFor(map.group,map.map);
    if(myPath.empty())
        return;
    std::string path=fireredDir_+"/"+myPath+".xml";
    std::ofstream out(path);
    if(!out)
    {
        std::cerr << "Cannot write " << path << std::endl;
        writeFailed_=true;
        return;
    }
    std::string type=naming_.typeFor(map.group,map.map);
    std::string zone=naming_.zoneFor(map.group,map.map);
    std::string name=naming_.displayFor(map.group,map.map);
    out << "<map type=\"" << type << "\"";
    if(!zone.empty())
        out << " zone=\"" << zone << "\"";
    // per-map background music: "music/<name>.<ext>", RELATIVE TO THE LABEL ROOT
    // (= datapackPathMain() "datapack/map/main/<label>/"), which is how the client
    // resolves every music ref — gen2's zone files use exactly this form.  (NOT a
    // "../"-to-the-map path: the ref is joined to datapackPathMain()/Base, never to
    // the map's own directory, so "../music/..." resolves outside the datapack.)
    // The engine reads this from the .tmx <property> (writeMap), not the .xml; we
    // keep it here too for the per-map metadata convention.
    if(map.music!=0 && map.music!=0xFFFF)
        out << " backgroundsound=\"music/" << musicFileBase(map.music) << ".opus\"";
    out << ">\n";
    out << " <name>" << name << "</name>\n";

    // Wild encounters ("monster on map").
    const WildSet *wild=wild_.find(map.group,map.origMap);
    if(wild!=nullptr)
    {
        emitWildList(out,"grass",wild->land);
        emitWildList(out,"water",wild->water);
        emitWildList(out,"waterOldRod",wild->rodOld);
        emitWildList(out,"waterGoodRod",wild->rodGood);
        emitWildList(out,"waterSuperRod",wild->rodSuper);
        emitWildList(out,"rockSmash",wild->rock);
    }

    // Bot definitions.  EVERY bot placed in the .tmx is defined here (matching
    // ids via collectBots), so there are no dangling references.  A trainer
    // emits its fight party, a merchant its shop list; a plain NPC or a script
    // sign emits a single text step.  Spoken dialogue prose is intentionally
    // left empty (only the function/structure is kept).
    std::vector<MapBot> bots=collectBots(map);
    size_t bi=0;
    while(bi<bots.size())
    {
        const MapBot &b=bots[bi];
        ScriptResult res;
        if(!b.isSign)
            res=script_.classify(b.trainerType,b.scriptPtr);
        else
            res.kind=BotKind::None;
        bool emitted=false;
        if(res.kind==BotKind::Fight)
        {
            std::vector<PartyMon> party=script_.party(res.trainerId);
            if(!party.empty())
            {
                std::string tname=script_.trainerName(res.trainerId);
                out << " <bot id=\"" << b.id << "\">\n";
                if(!tname.empty())
                    out << "  <name><![CDATA[" << tname << "]]></name>\n";
                out << "  <step type=\"fight\" id=\"1\""
                    << (res.leader ? " leader=\"true\"" : "");
                // Real Gen3 sight radius -> engine fightRange (2..10, default 5)
                if(b.radius>0)
                {
                    int fr=static_cast<int>(b.radius)+1;
                    if(fr<2) fr=2;
                    if(fr>10) fr=10;
                    out << " fightRange=\"" << fr << "\"";
                }
                out << ">\n";
                if(res.introText!=0)
                {
                    std::vector<std::string> pg=Gen3Text::decodeSign(rom_,res.introText,512);
                    std::string s;
                    size_t k=0;
                    while(k<pg.size()){ if(k)s+="<br />"; s+=pg[k]; k++; }
                    if(!s.empty())
                        out << "   <start><![CDATA[" << s << "]]></start>\n";
                }
                if(res.defeatText!=0)
                {
                    std::vector<std::string> pg=Gen3Text::decodeSign(rom_,res.defeatText,512);
                    std::string s;
                    size_t k=0;
                    while(k<pg.size()){ if(k)s+="<br />"; s+=pg[k]; k++; }
                    if(!s.empty())
                        out << "   <win><![CDATA[" << s << "]]></win>\n";
                }
                size_t pi=0;
                while(pi<party.size())
                {
                    out << "   <monster id=\"" << party[pi].species << "\" level=\""
                        << static_cast<int>(party[pi].level) << "\"/>\n";
                    pi++;
                }
                // Prize money, Gen3 formula: lastMonLevel * classMoney * 4.  The
                // per-class money table isn't located in the ROM, so classMoney is
                // approximated — 25 for gym leaders (giving the canonical
                // level*100, e.g. a L40 ace -> 4000) and 15 for other trainers.
                int lastLevel=party.empty() ? 0 : static_cast<int>(party.back().level);
                int cash=lastLevel*(res.leader ? 100 : 60);
                if(cash>0)
                    out << "   <gain cash=\"" << cash << "\"/>\n";
                out << "  </step>\n </bot>\n";
                emitted=true;
            }
        }
        else if(res.kind==BotKind::Mart)
        {
            // Full seller bot: a text step offering Buy/Sell, the shop (buy) step
            // with the ROM's product list, and a sell step — matching the engine's
            // shop convention.  Ownership (martOwner_) already guarantees a single
            // seller per shop, so there are no duplicate sellers / phantom shops.
            std::string body;
            size_t ii=0;
            while(ii<res.itemIds.size())
            {
                std::string in=script_.itemName(res.itemIds[ii]);
                if(in.empty())
                {
                    // Hack ROMs have no per-game name table: fall back to the
                    // auto-located gItems names (the engine keys
                    // tempNameToItemId on the lowercase name).
                    std::unordered_map<uint16_t,std::string>::const_iterator f=
                        items_.gen3Name.find(res.itemIds[ii]);
                    if(f!=items_.gen3Name.cend())
                        in=f->second;
                }
                if(!in.empty())
                    body+="   <product item=\""+in+"\"/>\n";
                ii++;
            }
            if(!body.empty())
            {
                out << " <bot id=\"" << b.id << "\">\n"
                    << "  <name><![CDATA[Seller]]></name>\n"
                    << "  <step type=\"text\" id=\"1\">\n"
                    << "   <text><![CDATA[Welcome!<br /><a href=\"2\">Buy</a><br /><a href=\"3\">Sell</a>]]></text>\n"
                    << "  </step>\n"
                    << "  <step type=\"shop\" id=\"2\">\n"
                    << body
                    << "  </step>\n"
                    << "  <step type=\"sell\" id=\"3\"/>\n"
                    << " </bot>\n";
                emitted=true;
            }
        }
        else if(res.kind==BotKind::WildMon)
        {
            // Static one-off monster on the map (Mewtwo & co) — step type
            // "wild" (owner's contract, distinct from a trainer "fight"): a
            // WILD one-monster encounter on interaction (no fightRange — it
            // never chases), no cash.  Map_loader stores steps of any type
            // (Map_loader.cpp keeps step->steps[stepId] before the type
            // switch), so the map loads fine until the engine handles "wild".
            out << " <bot id=\"" << b.id << "\">\n"
                << "  <name><![CDATA[" << res.wildSpecies << "]]></name>\n"
                << "  <step type=\"wild\" id=\"1\">\n"
                << "   <monster id=\"" << res.wildSpecies << "\" level=\""
                << static_cast<int>(res.wildLevel) << "\"/>\n"
                << "  </step>\n </bot>\n";
            wildMonsTotal_++;
            emitted=true;
        }
        // SIGN or plain talking NPC -> the ROM text string, split into [Next]
        // pages (project owner's call to include the in-game text).  A sign also
        // gets a "Sign" name; an NPC keeps just its dialogue steps.
        if(!emitted)
        {
            std::vector<std::string> pages;
            uint32_t tptr=script_.signTextOffset(b.scriptPtr);
            if(tptr!=0)
                pages=Gen3Text::decodeSign(rom_,tptr,512);
            if(!pages.empty())
            {
                out << " <bot id=\"" << b.id << "\">\n";
                if(b.isSign)
                    out << "  <name><![CDATA[Sign]]></name>\n";
                size_t pi=0;
                while(pi<pages.size())
                {
                    std::string t=pages[pi];
                    if(pi+1<pages.size())
                        t+="<br /><a href=\"next\">[Next]</a>";
                    out << "  <step type=\"text\" id=\"" << (pi+1) << "\">\n   <text><![CDATA["
                        << t << "]]></text>\n  </step>\n";
                    pi++;
                }
                out << " </bot>\n";
            }
            else
                // No decodable text and no fight/shop metadata: define
                // the bot (so the .tmx reference resolves) but emit NO step — an
                // empty <text> step is never written.
                out << " <bot id=\"" << b.id << "\"></bot>\n";
        }
        bi++;
    }
    out << "</map>\n";
}
