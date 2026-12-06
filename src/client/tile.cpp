/*
 * Copyright (c) 2010-2017 OTClient <https://github.com/edubart/otclient>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "tile.h"
#include "item.h"
#include "thingtypemanager.h"
#include "map.h"
#include "game.h"
#include "localplayer.h"
#include "effect.h"
#include "protocolgame.h"
#include "lightview.h"
#include "spritemanager.h"
#include <framework/graphics/fontmanager.h>
#include <framework/util/extras.h>
#include <framework/core/adaptiverenderer.h>


#include <unordered_map>
#include <unordered_set>

namespace {
bool tacticalEnabled = false, tacticalBypass = false;
Position tacticalCenter;
std::unordered_set<int> tacticalWhitelist;
std::unordered_set<int> tacticalTransitions = {
166,167,293,294,369,370,385,394,411,412,413,414,428,432,433,434,437,438,469,476,482,483,484,485,566,567,594,595,600,601,604,605,607,609,610,615,855,856,859,868,874,877,1066,1067,1080,1156,1947,1950,1952,1954,1956,1958,1960,1962,1964,1966,1969,1971,1973,1975,1977,1978,2192,2194,2196,2198,4823,4824,4825,4826,5033,5035,5037,5039,5081,5257,5258,5259,5544,5691,5731,5763,6127,6128,6129,6130,6172,6173,6754,6755,6756,6909,6911,6913,6915,6917,6918,6919,6920,6921,6922,6923,6924,7053,7181,7182,7476,7477,7478,7479,7515,7516,7517,7518,7520,7521,7522,7542,7544,7546,7548,7729,7730,7731,7732,7733,7734,7735,7736,7755,7767,7768,7881,7887,7888,8144,8657,8658,8690,8709,8830,8831,8932,10206,516,602,603,612,613,628,775,878,1756,1757,1758,1761,1762,1763,1948,1949,1951,1953,1955,1957,1959,1961,1963,1965,1967,1968,1970,1972,1974,1976,2191,2193,2195,2197,5022,5023,5756,6910,6912,6914,6916,7543,7545,7547,7549,7771,8193};
std::unordered_set<Position, PositionHasher> tacticalWalls;
struct TacticalInfo {
    TilePtr tile;
    ItemPtr ground;
    bool solid=false, blocked=false, removable=false, temporary=false, transition=false, custom=false, unknown=false;
};
std::unordered_map<Position,TacticalInfo,PositionHasher> tacticalInspection;
const int dx[] = {0,1,0,-1}, dy[] = {-1,0,1,0};
bool transition(int id) { return tacticalTransitions.count(id)!=0; }
bool custom(int id) { return tacticalWhitelist.count(id)!=0; }
TacticalInfo inspectTactical(const Position& p) {
    auto found=tacticalInspection.find(p);
    if(found!=tacticalInspection.end()) return found->second;
    TacticalInfo d;
    if(p.isValid()) d.tile=g_map.getTile(p);
    if(d.tile) {
        d.ground=d.tile->getGround();
        for(const auto& i:d.tile->getItems()) {
            int id=i->getId();
            d.transition |= transition(id); d.custom |= custom(id);
            d.temporary |= id==2128 || id==2130;
            if(!g_things.isValidDatId(id,ThingCategoryItem)) { d.unknown=true; continue; }
            bool w=i->isNotWalkable(), m=i->isNotMoveable();
            d.solid |= w&&m; d.blocked |= w; d.removable |= w&&!m&&i!=d.ground;
        }
    }
    tacticalInspection.emplace(p,d);
    return d;
}
bool clearTactical(const Position& p) { if(!p.isValid()) return false; auto d=inspectTactical(p); return !d.ground&&!d.solid&&!d.unknown; }
bool validTactical(const Position& p,bool dest) { if(!p.isValid()) return false; auto d=inspectTactical(p); return d.ground&&!d.solid&&!d.unknown&&(!dest||!d.transition); }
bool upTactical(const Position& p) {
    if(p.z==0||p.z==8) return false;
    auto d=inspectTactical(p);
    if(!d.solid||d.unknown||!validTactical(p.translated(0,0,-1),true)) return false;
    for(int k=0;k<4;++k) { auto s=p.translated(dx[k],dy[k]); if(validTactical(s,false)&&clearTactical(s.translated(0,0,-1))) return true; }
    return false;
}
bool downTactical(const Position& p) {
    if(p.z==7||p.z>=15||!clearTactical(p)||!validTactical(p.translated(0,0,1),true)) return false;
    for(int k=0;k<4;++k) if(validTactical(p.translated(dx[k],dy[k]),false)) return true;
    return false;
}
struct TacticalDraw { bool visible=false, normalize=false, all=false, lower=false, revealTransition=false,revealCustom=false,down=false; ItemPtr ground, blocker; };
std::unordered_map<Position,TacticalDraw,PositionHasher> tacticalDraws;
TacticalDraw tacticalDecision(Tile* tile) {
    const auto p=tile->getPosition();
    auto f=tacticalDraws.find(p); if(f!=tacticalDraws.end()) return f->second;
    TacticalDraw r; auto d=inspectTactical(p); r.ground=d.ground;
    if(p.z==tacticalCenter.z) {
        r.all=upTactical(p);
        if(r.all) tacticalWalls.insert(p);
        bool creature=tile->hasCreature();
        r.visible=d.transition||r.all||(!tile->hasFlag(TILESTATE_PROTECTIONZONE)&&(d.temporary||creature||(d.ground&&((d.removable&&!d.solid)||(d.unknown?tile->isWalkable():!d.blocked&&!tile->hasBlockingCreature())))));
        if(r.visible&&!r.all&&creature&&std::abs(int(p.x)-int(tacticalCenter.x))<=1&&std::abs(int(p.y)-int(tacticalCenter.y))<=1) {
            bool other=false; for(const auto& c:tile->getCreatures()) if(!c->isLocalPlayer()) other=true;
            if(other) { auto items=tile->getItems(); for(auto it=items.rbegin();it!=items.rend();++it) { auto i=*it; if(i->isGround()||i->isGroundBorder()||i->isOnBottom()||i->isOnTop()) continue; if(!i->isNotMoveable()) r.blocker=i; break; } }
        }
        r.normalize=r.visible&&!r.all&&d.ground&&!transition(d.ground->getId())&&!custom(d.ground->getId())&&!d.ground->isNotWalkable()&&!d.ground->isNotPathable()&&(creature||d.temporary||d.removable||!d.blocked);
    } else {
        r.lower=true;
        if(p.z==tacticalCenter.z+1) {
            r.all=tacticalWalls.count(p)!=0;
            auto above=p.translated(0,0,-1);
            r.down=downTactical(above);
            bool opening=!inspectTactical(above).ground||!inspectTactical(above.translated(1,1)).ground;
            r.revealTransition=d.transition&&opening; r.revealCustom=d.custom&&opening;
        }
    }
    tacticalDraws.emplace(p,r); return r;
}
}
bool tacticalIsEnabled() { return tacticalEnabled; }
bool tacticalIsActive() { return tacticalEnabled&&!tacticalBypass&&g_game.getLocalPlayer()!=nullptr; }
void tacticalSetEnabled(bool v) { tacticalEnabled=v; }
void tacticalSetBypass(bool v) { tacticalBypass=v; }
void tacticalAddWhitelist(int id) { tacticalWhitelist.insert(id); }
void tacticalRemoveWhitelist(int id) { tacticalWhitelist.erase(id); }
void tacticalClearWhitelist() { tacticalWhitelist.clear(); }
void tacticalBeginFrame() {
    tacticalInspection.clear(); tacticalDraws.clear();
    auto player=g_game.getLocalPlayer();
    if(player) tacticalCenter=player->getPosition();
    else { tacticalWalls.clear(); tacticalBypass=false; }
}
bool tacticalShow(Tile* tile,const ThingPtr& thing) {
    if(!tacticalIsActive()||!thing->isItem()) return true;
    auto r=tacticalDecision(tile); int id=thing->getId();
    bool ground=thing->isGround();
    if(r.lower) return r.all||(ground&&(r.down||r.revealTransition))||(r.revealTransition&&transition(id))||(r.revealCustom&&custom(id));
    return custom(id)||(r.visible&&(r.all||ground||transition(id)||id==2981||id==2128||id==2130||(r.blocker&&r.blocker.get()==thing.get())||!g_things.isValidDatId(id,ThingCategoryItem)||thing->isNotWalkable()||thing->isNotPathable()));
}
void tacticalDrawThing(Tile* tile,const ThingPtr& thing,const Point& dest,LightView* lightView) {
    if(tacticalIsActive()&&thing->isGround()&&tacticalDecision(tile).normalize&&g_things.isValidDatId(429,ThingCategoryItem)) {
        g_things.rawGetThingType(429,ThingCategoryItem)->draw(dest,0,0,0,0,0,Color::white,lightView);
    } else thing->draw(dest,true,lightView);
}
void tacticalLevitate() {
    if(!tacticalIsActive()) return;
    auto player=g_game.getLocalPlayer(); auto p=player->getPosition();
    tacticalInspection.clear();
    int best=-1,score=-1; bool up=false;
    for(int k=0;k<4;++k) {
        auto front=p.translated(dx[k],dy[k]);
        for(int mode=0;mode<2;++mode) {
            bool ok=mode==0?(p.z!=0&&p.z!=8&&clearTactical(p.translated(0,0,-1))&&validTactical(front.translated(0,0,-1),true)):(p.z!=7&&p.z<15&&clearTactical(front)&&validTactical(front.translated(0,0,1),true));
            int s=(int(player->getDirection())==k?100:0)+(mode==0?10:0);
            if(ok&&s>score) {score=s;best=k;up=mode==0;}
        }
    }
    if(best<0) return;
    if(up) {auto front=p.translated(dx[best],dy[best]); if(upTactical(front)) tacticalWalls.insert(front);}
    if(int(player->getDirection())!=best) g_game.turn(static_cast<Otc::Direction>(best));
    g_game.talk(up?"exani hur up":"exani hur down");
}

Tile::Tile(const Position& position) :
    m_position(position),
    m_drawElevation(0),
    m_minimapColor(0),
    m_flags(0)
{
}

void Tile::drawGround(const Point& dest, LightView* lightView)
{
    m_topDraws = 0;
    m_drawElevation = 0;
    if (m_fill != Color::alpha) {
        g_drawQueue->addFilledRect(Rect(dest, g_sprites.spriteSize(), g_sprites.spriteSize()), m_fill);
        return;
    }

    // ground
    for (const ThingPtr& thing : m_things) {
        if (!thing->isGround() && !thing->isGroundBorder() && (g_game.getFeature(Otc::GameMapDrawGroundFirst) || !thing->isOnBottom()))
            break;
        if (thing->isHidden() || !tacticalShow(this, thing))
            continue;

        tacticalDrawThing(this, thing, dest - m_drawElevation * g_sprites.getOffsetFactor(), lightView);
        m_drawElevation = std::min<uint8_t>(m_drawElevation + thing->getElevation(), Otc::MAX_ELEVATION);
    }
}

void Tile::drawBottom(const Point& dest, LightView* lightView)
{
    if (m_fill != Color::alpha)
        return;

    // bottom things, only when GameMapDrawGroundFirst is active
    if (g_game.getFeature(Otc::GameMapDrawGroundFirst)) {
        bool afterBottom = false;
        for (const ThingPtr& thing : m_things) {
            if (thing->isOnBottom())
                afterBottom = true;
            if (!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom())
                break;
            if (thing->isHidden() || !afterBottom || !tacticalShow(this, thing))
                continue;

            tacticalDrawThing(this, thing, dest - m_drawElevation * g_sprites.getOffsetFactor(), lightView);
            m_drawElevation = std::min<uint8_t>(m_drawElevation + thing->getElevation(), Otc::MAX_ELEVATION);
        }
    }

    // common items, reverse order
    int redrawPreviousTopW = 0, redrawPreviousTopH = 0;
    for (auto it = m_things.rbegin(); it != m_things.rend(); ++it) {
        const ThingPtr& thing = *it;
        if (thing->isOnTop() || thing->isOnBottom() || thing->isGroundBorder() || thing->isGround() || thing->isCreature())
            break;
        if (thing->isHidden())
            continue;

        if (tacticalShow(this, thing)) {
            tacticalDrawThing(this, thing, dest - m_drawElevation * g_sprites.getOffsetFactor(), lightView);
            m_drawElevation = std::min<uint8_t>(m_drawElevation + thing->getElevation(), Otc::MAX_ELEVATION);
        }

        if (thing->isLyingCorpse()) {
            redrawPreviousTopW = std::max<int>(thing->getWidth() - 1, redrawPreviousTopW);
            redrawPreviousTopH = std::max<int>(thing->getHeight() - 1, redrawPreviousTopH);
        }
    }

    if (!g_game.getFeature(Otc::GameMapIgnoreCorpseCorrection)) {
        for (int x = -redrawPreviousTopW; x <= 0; ++x) {
            for (int y = -redrawPreviousTopH; y <= 0; ++y) {
                if (x == 0 && y == 0)
                    continue;
                if (const TilePtr& tile = g_map.getTile(m_position.translated(x, y))) {
                    tile->drawCreatures(dest + Point(x * g_sprites.spriteSize(), y * g_sprites.spriteSize()), lightView);
                    tile->drawTop(dest + Point(x * g_sprites.spriteSize(), y * g_sprites.spriteSize()), lightView);
                }
            }
        }
    }

    if (lightView && hasTranslucentLight()) {
        lightView->addLight(dest + Point(16, 16), 215, 1);
    }
}

void Tile::drawCreatures(const Point& dest, LightView* lightView)
{
    if (m_fill != Color::alpha)
        return;
    if (m_topDraws < m_topCorrection)
        return;

    // walking creatures
    for (const CreaturePtr& creature : m_walkingCreatures) {
        if (creature->isHidden())
            continue;
        Point creatureDest(dest.x + ((creature->getPrewalkingPosition().x - m_position.x) * g_sprites.spriteSize() - m_drawElevation * g_sprites.getOffsetFactor()),
                           dest.y + ((creature->getPrewalkingPosition().y - m_position.y) * g_sprites.spriteSize() - m_drawElevation * g_sprites.getOffsetFactor()));
        creature->draw(creatureDest, true, lightView);
    }

    // creatures
    std::vector<CreaturePtr> creaturesToDraw;
    int limit = g_adaptiveRenderer.creaturesLimit();
    for (auto& thing : m_things) {
        if (!thing->isCreature() || thing->isHidden())
            continue;
        if (limit-- <= 0)
            break;
        CreaturePtr creature = thing->static_self_cast<Creature>();
        if (!creature || creature->isWalking())
            continue;
        creature->draw(dest - m_drawElevation * g_sprites.getOffsetFactor(), true, lightView);
    }
}

void Tile::drawTop(const Point& dest, LightView* lightView)
{
    if (m_fill != Color::alpha)
        return;
    if (m_topDraws++ < m_topCorrection)
        return;

    // walking creatures
    for (const CreaturePtr& creature : m_walkingCreatures) {
        if (creature->isHidden())
            continue;
        Point creatureDest(dest.x + ((creature->getPrewalkingPosition().x - m_position.x) * g_sprites.spriteSize() - m_drawElevation * g_sprites.getOffsetFactor()),
                   dest.y + ((creature->getPrewalkingPosition().y - m_position.y) * g_sprites.spriteSize() - m_drawElevation * g_sprites.getOffsetFactor()));
        creature->draw(creatureDest, true, lightView);
    }

    // creatures
    std::vector<CreaturePtr> creaturesToDraw;
    int limit = g_adaptiveRenderer.creaturesLimit();
    for (auto& thing : m_things) {
        if (!thing->isCreature() || thing->isHidden())
            continue;
        if (limit-- <= 0)
            break;
        CreaturePtr creature = thing->static_self_cast<Creature>();
        if (!creature || creature->isWalking())
            continue;
        creature->draw(dest - m_drawElevation * g_sprites.getOffsetFactor(), true, lightView);
    }

    // effects
    limit = std::min<int>((int)m_effects.size() - 1, g_adaptiveRenderer.effetsLimit());
    for (int i = limit; i >= 0; --i) {
        if (m_effects[i]->isHidden())
            continue;
        m_effects[i]->draw(dest - m_drawElevation * g_sprites.getOffsetFactor(), m_position.x - g_map.getCentralPosition().x, m_position.y - g_map.getCentralPosition().y, true, lightView);
    }

    // top
    for (const ThingPtr& thing : m_things) {
        if (!thing->isOnTop() || thing->isHidden() || !tacticalShow(this, thing))
            continue;
        tacticalDrawThing(this, thing, dest, lightView);
    }
}


void Tile::calculateCorpseCorrection() {
    m_topCorrection = 0;

    if (g_game.getFeature(Otc::GameMapIgnoreCorpseCorrection))
        return;

    int redrawPreviousTopW = 0, redrawPreviousTopH = 0;
    for(auto it = m_things.rbegin(); it != m_things.rend(); ++it) {
        const ThingPtr& thing = *it;
        if(!thing->isLyingCorpse()) {
            continue;
        }
        if (thing->isHidden())
            continue;
        redrawPreviousTopW = std::max<int>(thing->getWidth() - 1, redrawPreviousTopW);
        redrawPreviousTopH = std::max<int>(thing->getHeight() - 1, redrawPreviousTopH);
    }

    for (int x = -redrawPreviousTopW; x <= 0; ++x) {
        for (int y = -redrawPreviousTopH; y <= 0; ++y) {
            if (x == 0 && y == 0)
                continue;
            if (const TilePtr& tile = g_map.getTile(m_position.translated(x, y)))
                tile->m_topCorrection += 1;
        }
    }
}

void Tile::drawTexts(Point dest)
{
    if (m_timerText && g_clock.millis() < m_timer) {
        if (m_text && m_text->hasText())
            dest.y -= 8;
        m_timerText->setText(stdext::format("%.01f", (m_timer - g_clock.millis()) / 1000.));
        m_timerText->drawText(dest, Rect(dest.x - 64, dest.y - 64, 128, 128));
        dest.y += 16;
    }

    if (m_text && m_text->hasText()) {
        m_text->drawText(dest, Rect(dest.x - 64, dest.y - 64, 128, 128));
    }
}

void Tile::drawWidget(Point dest)
{
    if (!m_widget)
        return;
    
    Rect dest_rect = m_widget->getRect();
    dest.x += m_widget->getMarginLeft();
    dest.x -= m_widget->getMarginRight();
    dest.y += m_widget->getMarginTop();
    dest.y -= m_widget->getMarginBottom();
    dest_rect = Rect(dest - Point(dest_rect.width() / 2 - g_sprites.spriteSize(), dest_rect.height() / 2 - g_sprites.spriteSize()), dest_rect.width(), dest_rect.height());
    m_widget->setRect(dest_rect);
    m_widget->draw(dest_rect, Fw::ForegroundPane);
}

void Tile::clean()
{
    while(!m_things.empty())
        removeThing(m_things.front());
    
    if (m_widget) {
        m_widget->destroy();
        m_widget = nullptr;
    }
}

void Tile::addWalkingCreature(const CreaturePtr& creature)
{
    m_walkingCreatures.push_back(creature);
}

void Tile::removeWalkingCreature(const CreaturePtr& creature)
{
    auto it = std::find(m_walkingCreatures.begin(), m_walkingCreatures.end(), creature);
    if(it != m_walkingCreatures.end())
        m_walkingCreatures.erase(it);
}

void Tile::addThing(const ThingPtr& thing, int stackPos)
{
    if(!thing)
        return;

    if(thing->isEffect()) {
        if(thing->isTopEffect())
            m_effects.insert(m_effects.begin(), thing->static_self_cast<Effect>());
        else
            m_effects.push_back(thing->static_self_cast<Effect>());
    } else {
        // priority                                    854
        // 0 - ground,                        -->      -->
        // 1 - ground borders                 -->      -->
        // 2 - bottom (walls),                -->      -->
        // 3 - on top (doors)                 -->      -->
        // 4 - creatures, from top to bottom  <--      -->
        // 5 - items, from top to bottom      <--      <--
        if(stackPos < 0 || stackPos == 255) {
            int priority = thing->getStackPriority();

            // -1 or 255 => auto detect position
            // -2        => append

            bool append;
            if(stackPos == -2)
                append = true;
            else {
                append = (priority <= 3);

                // newer protocols does not store creatures in reverse order
                if(g_game.getClientVersion() >= 854 && priority == 4)
                    append = !append;
            }

            for(stackPos = 0; stackPos < (int)m_things.size(); ++stackPos) {
                int otherPriority = m_things[stackPos]->getStackPriority(); 
                if((append && otherPriority > priority) || (!append && otherPriority >= priority))
                    break;
            }
        } else if(stackPos > (int)m_things.size())
            stackPos = m_things.size();

        m_things.insert(m_things.begin() + stackPos, thing);

        if(!g_game.getFeature(Otc::GameNewCreatureStacking) && m_things.size() > MAX_THINGS)
            removeThing(m_things[MAX_THINGS]);

        /*
        // check stack priorities
        // this code exists to find stackpos bugs faster
        int lastPriority = 0;
        for(const ThingPtr& thing : m_things) {
            int priority = thing->getStackPriority();
            VALIDATE(lastPriority <= priority);
            lastPriority = priority;
        }
        */
    }

    thing->setPosition(m_position);
    thing->onAppear();

    if(thing->isTranslucent())
        checkTranslucentLight();

    if(g_game.isTileThingLuaCallbackEnabled())
        callLuaField("onAddThing", thing);
}

bool Tile::removeThing(ThingPtr thing)
{
    if(!thing)
        return false;

    bool removed = false;

    if(thing->isEffect()) {
        EffectPtr effect = thing->static_self_cast<Effect>();
        auto it = std::find(m_effects.begin(), m_effects.end(), effect);
        if(it != m_effects.end()) {
            m_effects.erase(it);
            removed = true;
        }
    } else {
        auto it = std::find(m_things.begin(), m_things.end(), thing);
        if(it != m_things.end()) {
            m_things.erase(it);
            removed = true;
        }
    }

    if (thing->isCreature()) {
        m_lastCreature = thing->getId();
    }

    thing->onDisappear();

    if(thing->isTranslucent())
        checkTranslucentLight();

    if (g_game.isTileThingLuaCallbackEnabled() && removed) {
        callLuaField("onRemoveThing", thing);
    }

    return removed;
}

ThingPtr Tile::getThing(int stackPos)
{
    if(stackPos >= 0 && stackPos < (int)m_things.size())
        return m_things[stackPos];
    return nullptr;
}

EffectPtr Tile::getEffect(uint16 id)
{
    for(const EffectPtr& effect : m_effects)
        if(effect->getId() == id)
            return effect;
    return nullptr;
}

bool Tile::hasThing(const ThingPtr& thing)
{
    return std::find(m_things.begin(), m_things.end(), thing) != m_things.end();
}

int Tile::getThingStackPos(const ThingPtr& thing)
{
    for(uint stackpos = 0; stackpos < m_things.size(); ++stackpos)
        if(thing == m_things[stackpos])
            return stackpos;
    return -1;
}

ThingPtr Tile::getTopThing()
{
    if(isEmpty())
        return nullptr;
    for(const ThingPtr& thing : m_things)
        if(!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop() && !thing->isCreature())
            return thing;
    return m_things[m_things.size() - 1];
}

std::vector<ItemPtr> Tile::getItems()
{
    std::vector<ItemPtr> items;
    for(const ThingPtr& thing : m_things) {
        if(!thing->isItem())
            continue;
        ItemPtr item = thing->static_self_cast<Item>();
        items.push_back(item);
    }
    return items;
}

std::vector<CreaturePtr> Tile::getCreatures()
{
    std::vector<CreaturePtr> creatures;
    for(const ThingPtr& thing : m_things) {
        if(thing->isCreature())
            creatures.push_back(thing->static_self_cast<Creature>());
    }
    return creatures;
}

ItemPtr Tile::getGround()
{
    ThingPtr firstObject = getThing(0);
    if(!firstObject)
        return nullptr;
    if(firstObject->isGround() && firstObject->isItem())
        return firstObject->static_self_cast<Item>();
    return nullptr;
}

int Tile::getGroundSpeed()
{
    if (m_speed)
        return m_speed;
    int groundSpeed = 100;
    if(ItemPtr ground = getGround())
        groundSpeed = ground->getGroundSpeed();
    return groundSpeed;
}

uint8 Tile::getMinimapColorByte()
{
    uint8 color = 255; // alpha
    if(m_minimapColor != 0)
        return m_minimapColor;

    for(const ThingPtr& thing : m_things) {
        if(!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop())
            break;
        uint8 c = thing->getMinimapColor();
        if(c != 0)
            color = c;
    }
    return color;
}

ThingPtr Tile::getTopLookThing()
{
    if(isEmpty())
        return nullptr;

    for(uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if(!thing->isIgnoreLook() && (!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop()))
            return thing;
    }

    return m_things[0];
}

ThingPtr Tile::getTopLookThingEx(Point offset)
{
    auto creature = getTopCreatureEx(offset);
    if (creature)
        return creature;

    if (isEmpty())
        return nullptr;

    for (uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if (!thing->isIgnoreLook() && (!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop() && !thing->isCreature()))
            return thing;
    }

    return m_things[0];
}

ThingPtr Tile::getTopUseThing()
{
    if(isEmpty())
        return nullptr;

    for(uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if (thing->isForceUse() || (!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop() && !thing->isCreature() && !thing->isSplash()))
            return thing;
    }

    for (uint i = m_things.size() - 1; i > 0; --i) {
        ThingPtr thing = m_things[i];
        if (!thing->isSplash() && !thing->isCreature())
            return thing;
    }

    return m_things[0];
}

CreaturePtr Tile::getTopCreature()
{
    CreaturePtr creature;
    for(uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if(thing->isLocalPlayer()) // return local player if there is no other creature
            creature = thing->static_self_cast<Creature>();
        else if(thing->isCreature() && !thing->isLocalPlayer())
            return thing->static_self_cast<Creature>();
    }
    if(!creature && !m_walkingCreatures.empty())
        creature = m_walkingCreatures.back();

    // check for walking creatures in tiles around
    if(!creature) {
        for(int xi=-1;xi<=1;++xi) {
            for(int yi=-1;yi<=1;++yi) {
                Position pos = m_position.translated(xi, yi);
                if(pos == m_position)
                    continue;

                const TilePtr& tile = g_map.getTile(pos);
                if(tile) {
                    for(const CreaturePtr& c : tile->getCreatures()) {
                        if(c->isWalking() && c->getLastStepFromPosition() == m_position && c->getStepProgress() < 0.75f) {
                            creature = c;
                        }
                    }
                }
            }
        }
    }
    return creature;
}

CreaturePtr Tile::getTopCreatureEx(Point offset)
{
    static const int cords[][2] = { {1,1}, {0,1}, {1, 0}, {-1, 1}, {0, 0}, {1, -1}, {-1, 0}, {0, -1}, {-1, -1} };

    CreaturePtr localPlayer = nullptr;
    Point localPlayerOffset;

    for (auto& xy : cords) {
        Position pos = m_position.translated(xy[0], xy[1]);
        const TilePtr& tile = g_map.getTile(pos);
        if (!tile) continue;
        for (const CreaturePtr& c : tile->getCreatures()) {
            if (c->isLocalPlayer()) {
                localPlayer = c;
                localPlayerOffset = Point(offset.x - xy[0] * g_sprites.spriteSize(), offset.y - xy[1] * g_sprites.spriteSize());
                continue;
            }
            if (c->isInsideOffset(Point(offset.x - xy[0] * g_sprites.spriteSize(), offset.y - xy[1] * g_sprites.spriteSize())))
                return c;
        }
    }

    if (localPlayer && localPlayer->isInsideOffset(localPlayerOffset))
        return localPlayer;

    return nullptr;
}

ThingPtr Tile::getTopMoveThing()
{
    if(isEmpty())
        return nullptr;

    for(uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if(!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop() && !thing->isCreature()) {
            if(i > 0 && thing->isNotMoveable())
                return m_things[i-1];
            return thing;
        }
    }

    for(const ThingPtr& thing : m_things) {
        if(thing->isCreature())
            return thing;
    }

    return m_things[0];
}

ThingPtr Tile::getTopMultiUseThing()
{
    if (isEmpty())
        return nullptr;

    if (CreaturePtr topCreature = getTopCreature())
        return topCreature;

    for (uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if (thing->isForceUse())
            return thing;
    }

    for (uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if (!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop()) {
            if (i > 0 && thing->isSplash())
                return m_things[i - 1];
            return thing;
        }
    }

    return m_things.back();
}

ThingPtr Tile::getTopMultiUseThingEx(Point offset)
{
    if (CreaturePtr topCreature = getTopCreatureEx(offset))
        return topCreature;

    if (isEmpty())
        return nullptr;

    for (uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if (thing->isForceUse() && !thing->isCreature())
            return thing;
    }

    for (uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if (!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop() && !thing->isCreature()) {
            if (i > 0 && thing->isSplash())
                return m_things[i - 1];
            return thing;
        }
    }

    for (uint i = m_things.size() - 1; i > 0; --i) {
        ThingPtr thing = m_things[i];
        if (!thing->isCreature())
            return thing;
    }

    return m_things[0];
}

bool Tile::isWalkable(bool ignoreCreatures)
{
    if(!getGround())
        return false;

    for(const ThingPtr& thing : m_things) {
        if(thing->isNotWalkable())
            return false;

        if(!ignoreCreatures) {
            if(thing->isCreature()) {
                CreaturePtr creature = thing->static_self_cast<Creature>();
                if(!creature->isPassable() && creature->canBeSeen() && !creature->isLocalPlayer())
                    return false;
            }
        }
    }
    return true;
}

bool Tile::isPathable()
{
    for(const ThingPtr& thing : m_things)
        if(thing->isNotPathable())
            return false;
    return true;
}

bool Tile::isFullGround()
{
    ItemPtr ground = getGround();
    if(ground && ground->isFullGround())
        return true;
    return false;
}

bool Tile::isFullyOpaque()
{
    ThingPtr firstObject = getThing(0);
    return firstObject && firstObject->isFullGround();
}

bool Tile::isSingleDimension()
{
    if(!m_walkingCreatures.empty())
        return false;
    for(const ThingPtr& thing : m_things)
        if(thing->getHeight() != 1 || thing->getWidth() != 1)
            return false;
    return true;
}

bool Tile::isLookPossible()
{
    for (const ThingPtr& thing : m_things)
        if (thing->blockProjectile())
            return false;
    return true;
}

bool Tile::isBlockingProjectile()
{
    for (const ThingPtr& thing : m_things)
        if (thing->blockProjectile())
            return true;
    return false;
}

bool Tile::isClickable()
{
    bool hasGround = false;
    bool hasOnBottom = false;
    bool hasIgnoreLook = false;
    for(const ThingPtr& thing : m_things) {
        if(thing->isGround())
            hasGround = true;
        if(thing->isOnBottom())
            hasOnBottom = true;
        if((hasGround || hasOnBottom) && !hasIgnoreLook)
            return true;
    }
    return false;
}

bool Tile::isEmpty()
{
    return m_things.size() == 0;
}

bool Tile::isDrawable()
{
    return !m_things.empty() || !m_walkingCreatures.empty() || !m_effects.empty();
}

bool Tile::mustHookEast()
{
    for(const ThingPtr& thing : m_things)
        if(thing->isHookEast())
            return true;
    return false;
}

bool Tile::mustHookSouth()
{
    for(const ThingPtr& thing : m_things)
        if(thing->isHookSouth())
            return true;
    return false;
}

bool Tile::hasCreature()
{
    for(const ThingPtr& thing : m_things)
        if(thing->isCreature())
            return true;
    return false;
}

bool Tile::hasBlockingCreature()
{
    for (const ThingPtr& thing : m_things)
        if (thing->isCreature() && !thing->static_self_cast<Creature>()->isPassable() && !thing->isLocalPlayer())
            return true;
    return false;
}

bool Tile::limitsFloorsView(bool isFreeView)
{
    // ground and walls limits the view
    ThingPtr firstThing = getThing(0);

    if(isFreeView) {
        if(firstThing && !firstThing->isDontHide() && (firstThing->isGround() || firstThing->isOnBottom()))
            return true;
    } else if(firstThing && !firstThing->isDontHide() && (firstThing->isGround() || (firstThing->isOnBottom() && firstThing->blockProjectile())))
        return true;
    return false;
}


bool Tile::canErase()
{
    return m_walkingCreatures.empty() && m_effects.empty() && m_things.empty() && m_flags == 0 && m_minimapColor == 0;
}

int Tile::getElevation()
{
    int elevation = 0;
    for(const ThingPtr& thing : m_things)
        if(thing->getElevation() > 0)
            elevation++;
    return elevation;
}

bool Tile::hasElevation(int elevation)
{
    return getElevation() >= elevation;
}

void Tile::checkTranslucentLight()
{
    if(m_position.z != Otc::SEA_FLOOR)
        return;

    Position downPos = m_position;
    if(!downPos.down())
        return;

    TilePtr tile = g_map.getOrCreateTile(downPos);
    if(!tile)
        return;

    bool translucent = false;
    for(const ThingPtr& thing : m_things) {
        if(thing->isTranslucent() || thing->hasLensHelp()) {
            translucent = true;
            break;
        }
    }

    if(translucent)
        tile->m_flags |= TILESTATE_TRANSLUECENT_LIGHT;
    else
        tile->m_flags &= ~TILESTATE_TRANSLUECENT_LIGHT;
}

void Tile::setText(const std::string& text, Color color)
{
    if (!m_text) {
        m_text = StaticTextPtr(new StaticText());
    }
    m_text->setText(text);
    m_text->setColor(color);
}

std::string Tile::getText()
{
    return m_text ? m_text->getCachedText().getText() : "";
}

void Tile::setTimer(int time, Color color)
{
    if (time > 60000) {
        g_logger.warning("Max tile timer value is 300000 (300s)!");
        return;
    }
    m_timer = time + g_clock.millis();
    if (!m_timerText) {
        m_timerText = StaticTextPtr(new StaticText());
    }
    m_timerText->setColor(color);
}

int Tile::getTimer()
{
    return m_timerText ? std::max<int>(0, m_timer - g_clock.millis()) : 0;
}

void Tile::setFill(Color color)
{
    m_fill = color;
}

bool Tile::canShoot(int distance)
{
    auto player = g_game.getLocalPlayer();
    if (!player) return false;
    auto playerPos = player->getPrewalkingPosition();
    if(distance > 0 && std::max<int>(std::abs<int>(m_position.x - playerPos.x), std::abs<int>(m_position.y - playerPos.y)) > distance)
       return false;
    return g_map.isSightClear(playerPos, m_position);
}
