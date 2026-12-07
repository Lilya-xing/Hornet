#!/usr/bin/env python3
"""Render the seven Silksong crest weapon move-sets with shared pivots."""
from pathlib import Path
import json, math, re
import numpy as np
import UnityPy
from PIL import Image
from functools import lru_cache

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / 'assets'   # generated sprites, sounds and data (assets/res.qrc)
DATA = Path.home() / 'Library/Application Support/Steam/steamapps/common/Hollow Knight Silksong/Hollow Knight Silksong.app/Contents/Resources/Data/StreamingAssets/aa/StandaloneOSX'
CANVAS=(640,560); ORIGIN=(320,280)

def key(s): return re.sub(r'[^a-z0-9]+','_',s.lower()).strip('_')

PROFILES={
 'hunter': 'Knight', 'wanderer':'Hornet CrestWeapon Dagger Anim',
 'reaper':'Hornet CrestWeapon Scythe Anim', 'beast':'Hornet CrestWeapon Warrior Anim',
 'witch':'Hornet CrestWeapon Whip Anim', 'architect':'Hornet CrestWeapon Drill Lance Anim',
 'shaman':'Hornet CrestWeapon Shaman Anim',
}

def find_clip(clips, names):
    by={key(c.name):c for c in clips if getattr(c,'frames',None)}
    for n in names:
        if key(n) in by:return by[key(n)]
    return None

def alpha_gif(path, frames, durations, loop=0):
    """Write the frames as a lossless animated WebP with full 8-bit alpha.

    (Historic name.)  GIF only has 1-bit transparency and 255 colours, which
    turned the anti-aliased edges of the cloak, legs and the thin needle into
    jagged steps.  WebP keeps every texel and its alpha exactly and stores
    millisecond frame durations.  libwebp merges identical consecutive
    frames, which would shift frame indices the pet relies on; an invisible
    corner texel (alpha 0, alternating RGB, kept by exact=True) keeps every
    frame distinct.  Returns the written path (always .webp).
    """
    path = Path(path).with_suffix('.webp')
    enc = []
    for i, frame in enumerate(frames):
        f = frame.convert('RGBA').copy()
        if f.getpixel((0, 0))[3] == 0:
            f.putpixel((0, 0), (i % 2, 0, 0, 0))
        enc.append(f)
    ms = [max(10, int(round(d))) for d in durations]
    enc[0].save(path, format='WEBP', save_all=True, append_images=enc[1:], duration=ms,
                loop=0 if loop is None else loop, lossless=True, exact=True, quality=100, method=4)
    n = Image.open(path).n_frames
    assert n == len(enc), f'{path.name}: {n} frames written, {len(enc)} expected'
    return path

class Renderer:
    def __init__(self,data):
        UnityPy.config.FALLBACK_UNITY_VERSION='6000.0.50f1'
        paths=[data/'herodynamic_assets_all.bundle',data/'herocollections_assets_shared.bundle']
        paths += sorted(data.glob('herocollections_assets_crest*.bundle'))
        self.env=UnityPy.load(*(str(p) for p in paths if p.exists()))
        self.cols={}; self.libs={}
        for o in self.env.objects:
            if o.type.name!='MonoBehaviour':continue
            d=o.read()
            if getattr(d,'spriteCollectionName',''): self.cols[o.path_id]=d
            clips=getattr(d,'clips',None)
            if not clips:continue
            try: go=d.m_GameObject.read().m_Name
            except Exception: go=''
            if go=='Knight' or go.startswith('Hornet CrestWeapon '):
                self.libs[go]=[c for c in clips if getattr(c,'frames',None)]
        assert 'Knight' in self.libs
    def sprite(self,frame):
        return self.render_sprite(frame.spriteCollection.path_id, frame.spriteId)

    @lru_cache(maxsize=256)
    def render_sprite(self,collection_id,sprite_id):
        col=self.cols[collection_id]; d=col.spriteDefinitions[sprite_id]
        # Most collections keep atlas textures in ``textures``.  A few crest
        # effect collections put the atlas behind the material's _MainTex
        # reference instead (materialId is valid, but textures has one entry).
        if d.materialId < len(col.textures):
            texture_obj=col.textures[d.materialId].read()
        else:
            material=col.materials[d.materialId].read()
            main_tex=next((v.m_Texture for n,v in material.m_SavedProperties.m_TexEnvs
                           if n == '_MainTex'), None)
            if main_tex is None:
                raise RuntimeError(f'no _MainTex for {d.name}')
            texture_obj=main_tex.read()
        tex=np.asarray(texture_obj.image.convert('RGBA')); th,tw=tex.shape[:2]
        w=round((d.positions[1].x-d.positions[0].x)/d.texelSize.x); h=round((d.positions[2].y-d.positions[0].y)/d.texelSize.y)
        x,y=np.meshgrid((np.arange(w)+.5)/w,1-(np.arange(h)+.5)/h); uv=np.array([(v.x,v.y) for v in d.uvs])
        weights=np.stack([(1-x)*(1-y),x*(1-y),(1-x)*y,x*y]); u=(weights*uv[:,0,None,None]).sum(0); v=(weights*uv[:,1,None,None]).sum(0)
        px=np.clip(np.floor(u*tw).astype(int),0,tw-1); py=np.clip(np.floor((1-v)*th).astype(int),0,th-1)
        left=ORIGIN[0]+round(d.positions[0].x/d.texelSize.x); top=ORIGIN[1]-round(d.positions[2].y/d.texelSize.y)
        out=Image.new('RGBA',CANVAS); out.alpha_composite(Image.fromarray(tex[py,px]),(left,top)); return out
    def clip(self,lib,names): return find_clip(self.libs.get(lib,[]),names)
    def sequence(self,clip):
        # GIF stores centiseconds; round the source frame period to the
        # nearest 10 ms while keeping Qt away from fragile 10 ms frames.
        delay=max(20,int(1000/clip.fps/10.0+0.5)*10)
        return [self.sprite(f) for f in clip.frames],[delay]*len(clip.frames)
    def attack(self,body,effect,recovery):
        frames=[]; delays=[]; end=max(len(body.frames)*1000/body.fps, len(effect.frames)*1000/effect.fps if effect else 0)
        for t in range(0,math.ceil(end/20)*20,20):
            bi=min(len(body.frames)-1,int(t*body.fps/1000)); frame=self.sprite(body.frames[bi]).copy()
            if effect:
                ei=min(len(effect.frames)-1,int(t*effect.fps/1000))
                # Effects are authored against a dark atlas background. Use
                # luminance as coverage so black/purple atlas fringes do not
                # become a visible halo around the white hit flash.
                frame.alpha_composite(self.fx(self.sprite(effect.frames[ei])))
            frames.append(frame); delays.append(20)
        if recovery:
            f,d=self.sequence(recovery); frames+=f;delays+=d
        return frames,delays

    def concat_sequences(self, clips):
        """Concatenate real game clips without inventing in-between poses."""
        frames=[]; delays=[]
        for clip in clips:
            if clip is None: continue
            f,d=self.sequence(clip); frames.extend(f); delays.extend(d)
        return frames,delays

    def shaman_dash_attack(self, antic, leap, slash, effect, recovery):
        """Use the Shaman dash's actual antic/leap/slash phases."""
        frames,delays=self.concat_sequences([antic,leap])
        if slash is not None:
            f,d=self.attack(slash,effect,None); frames.extend(f); delays.extend(d)
        if recovery:
            f,d=self.sequence(recovery); frames.extend(f); delays.extend(d)
        return frames,delays

    def shaman_ranged_attack(self, body, effect, recovery):
        """Compose Shaman's cast: a local blade flash and a travelling blade.

        The Shaman crest does not use the other crests' melee-only timing.  In
        game the cast effect is spawned at Hornet's hand, then travels outward
        as a separate projectile while the cast pose finishes.  Keep both
        layers in the GIF so the ranged nature is visible at a glance.
        """
        frames=[]; delays=[]
        end=max(len(body.frames)*1000/body.fps,
                len(effect.frames)*1000/effect.fps if effect else 0)
        for t in range(0, math.ceil(end/20)*20, 20):
            bi=min(len(body.frames)-1, int(t*body.fps/1000))
            frame=self.sprite(body.frames[bi]).copy()
            if effect:
                ei=min(len(effect.frames)-1, int(t*effect.fps/1000))
                slash=self.light_layer(self.sprite(effect.frames[ei]))
                # A short hand flash accompanies the cast.
                if t < 120:
                    frame.alpha_composite(slash)
                # The second blade is the ranged projectile.  It leaves the
                # hand shortly after the flash and travels left in this
                # source orientation, without touching the 640px canvas edge.
                if t >= 60:
                    travel=min(170, round((t-60)/340*170))
                    # Keep the bright middle of the native blade-light while
                    # it travels; the source effect fades independently at
                    # the hand, but the projectile remains readable in the
                    # desktop companion's compact frame.
                    projectile_sprite=self.light_layer(self.sprite(effect.frames[min(3, max(1, ei))]))
                    projectile=Image.new('RGBA', CANVAS)
                    projectile.alpha_composite(projectile_sprite, (-travel, 0))
                    frame.alpha_composite(projectile)
            frames.append(frame); delays.append(20)
        if recovery:
            f,d=self.sequence(recovery); frames+=f;delays+=d
        return frames,delays

    def fx(self, sprite):
        """Slash effects: real colours and alpha (Sprites/Default-ColorFlash),
        except Shaman's Screen-blended effects (luminance only)."""
        return self.light_layer(sprite) if getattr(self, 'profile', '') == 'shaman' else sprite

    @staticmethod
    def light_layer(sprite):
        # FX only: interpret the dark blue/black halo as absence of light.
        # Never apply this to the body (its outlines and eyes must stay black).
        # White RGB + luminance coverage also avoids black palette fringes
        # when GIF's binary transparency is encoded.
        pixels=np.asarray(sprite).astype(np.float32)
        light=(pixels[:,:,:3] * np.array([.2126,.7152,.0722])).sum(axis=2)/255
        result=np.full(pixels.shape,255,dtype=np.uint8)
        result[:,:,3]=np.round(pixels[:,:,3]*light).astype(np.uint8)
        return Image.fromarray(result)
    def save(self,path,frames,delays): alpha_gif(path,frames,delays)

    def build(self,out,only=None):
        out.mkdir(parents=True,exist_ok=True)
        manifest=json.loads((out/'crest-manifest.json').read_text()) if only and (out/'crest-manifest.json').exists() else {}
        common=self.libs['Knight']
        for profile,lib in PROFILES.items():
            self.profile=profile
            if only and profile != only: continue
            # Explicit candidate order follows each crest's actual clip names.
            specs={
              'attack':(['slash','downslash'],['slasheffect','downslasheffect']),
              'attack_alt':(['slashalt'],['slasheffectalt']),
              'attack_up':(['upslash'],['upslasheffect','upslasheffect_old']),
              'attack_down':(['downspike','downslash','downslashalt','v3_down_slash'],['downslasheffect','downslasheffect_old','downslash_effect']),
              'attack_dash':(['dash_attack','dash_attack_1','dash_attack_2','wanderer_dash_attack','dash_attack_slash'],['dashstab_effect','dash_attack_effect','slash_effect_dash']),
              'attack_charged':(['slash_charged'],['slash_charged_effect']),
            }
            # Shaman's ordinary strike is the crest's DownSlash clip.  Its
            # matching effect is DownSlashEffect (SlashEffect starts with two
            # empty frames from the shared Knight set, making the blade flash
            # appear to be missing when the move is shown as a short GIF).
            if profile == 'shaman':
                specs['attack'] = (['downslash'], ['downslasheffect'])
                # There is no separate down-spike body in the shipped Shaman
                # set; do not expose a duplicate GIF under another label.
                specs.pop('attack_down', None)
            entries={}
            specials={}
            if profile == 'shaman':
                specials['bind_ground'] = ([
                    self.clip(lib,['bindcharge_ground']),
                    self.clip(lib,['bindcharge_heal_burst']),
                    self.clip(lib,['bindcharge_end']),
                ], {'type':'bind','segments':['BindCharge Ground','BindCharge Heal Burst','BindCharge End']})
                specials['bind_air'] = ([
                    self.clip(lib,['bindcharge_air']),
                    self.clip(lib,['bindcharge_heal_burst']),
                    self.clip(lib,['bindcharge_end']),
                ], {'type':'bind','segments':['BindCharge Air','BindCharge Heal Burst','BindCharge End']})
            # These are distinct, player-facing moves in the crest libraries,
            # not alternate names for the generic five attack slots.
            unique={
              'wanderer': {
                'wall_slash': (['wall_slash'], None),
                'dash_attack_alt': (['wanderer_dash_attack_alt'], None),
              },
              'reaper': {
                'dash_upper': (['dash_upper'], ['dash_upper_effect']),
                'v3_down_slash': (['v3_down_slash'], ['v3_down_slash_effect']),
              },
              'witch': {
                'revenge_slash': (['revenge_slash'], ['revenge_slasheffect']),
                'downspike_followup': (['downspike_followup'], None),
                'sprint_followup': (['sprint_followup'], ['sprint_followup_effect']),
              },
              'architect': {
                'drill_grind': (['drill_grind'], ['drill_grind_effect']),
                'drill_grind_charged': (['drill_grind_charged'], ['drill_grind_effect_charged']),
              },
              'beast': {
                'needle_art_dash': (['needleart_dash'], None),
              },
            }
            for outname,(body_names,effect_names) in unique.get(profile,{}).items():
                body=self.clip(lib,body_names)
                effect=self.clip(lib,effect_names) if effect_names else None
                if body is not None:
                    specials[outname]=((body,effect), {'type':'unique','body':body.name,
                                                        'effect':effect.name if effect else None})
            if profile == 'beast':
                spin_parts=[
                    self.clip(lib,['spinball_antic']),
                    (self.clip(lib,['spinball']), self.clip(lib,['spinball_effect'])),
                    (self.clip(lib,['spinball_grind']), self.clip(lib,['spinball_grind_effect'])),
                    self.clip(lib,['spinball_launch']),
                    self.clip(lib,['spinball_bounce']),
                    (self.clip(lib,['spinball_rebound']), self.clip(lib,['spinball_rebound_effect'])),
                ]
                specials['spinball']=(spin_parts, {'type':'phased','segments':['SpinBall Antic','SpinBall','SpinBall Grind','SpinBall Launch','SpinBall Bounce','SpinBall Rebound']})
                dash_body=self.clip(lib,['dash_spinball']); dash_effect=self.clip(lib,['dashspinball_effect'])
                if dash_body is not None:
                    specials['dash_spinball']=((dash_body,dash_effect), {'type':'unique','body':dash_body.name,
                                                                          'effect':dash_effect.name if dash_effect else None})
            for outname,(bodies,effects) in specs.items():
                body=self.clip(lib,bodies); effect=self.clip(lib,effects)
                if body is None: continue
                if profile == 'shaman' and outname == 'attack':
                    frames,delays=self.shaman_ranged_attack(body,effect,None)
                elif profile == 'shaman' and outname == 'attack_dash':
                    frames,delays=self.shaman_dash_attack(
                        self.clip(lib,['dash_attack_antic']),
                        self.clip(lib,['dash_attack_leap']),
                        body, self.clip(lib,['slash_effect_dash']), None)
                else:
                    # Charged clips already contain their complete timing;
                    # keep them as an unmodified native sequence.  DownSpike
                    # body frames already contain the weapon thrust; the
                    # shared DownSlashEffect is a broad white FX atlas with
                    # opaque fringe pixels, which reads as a second Hornet
                    # when composited in the small desktop sprite.
                    if outname == 'attack_down':
                        frames,delays=self.sequence(body)
                    else:
                        frames,delays=(self.sequence(body) if outname=='attack_charged'
                                       else self.attack(body,effect,None))
                # Two common idle poses make the switch back visually settle.
                # no idle tail: the pet returns to idle / fall / wall itself
                filename=f'crest_{profile}_{outname}.webp'; self.save(out/filename,frames,delays)
                entry={'file':filename,'body':body.name,'effect':effect.name if effect else None}
                if profile == 'shaman' and outname == 'attack':
                    entry['ranged'] = True
                    entry['projectile_motion'] = 'left'
                entries[outname] = entry
            for outname,(clips,metadata) in specials.items():
                if metadata.get('type') == 'unique':
                    body,effect=clips
                    frames,delays=self.attack(body,effect,None)
                elif metadata.get('type') == 'phased':
                    frames=[]; delays=[]
                    for part in clips:
                        if isinstance(part, tuple):
                            f,d=self.attack(part[0],part[1],None)
                        else:
                            f,d=self.sequence(part) if part is not None else ([],[])
                        frames.extend(f); delays.extend(d)
                else:
                    if not any(clips): continue
                    frames,delays=self.concat_sequences(clips)
                # no idle tail (see above)
                filename=f'crest_{profile}_{outname}.webp'; self.save(out/filename,frames,delays)
                entries[outname]={'file':filename, **metadata}
            manifest[profile]={'library':lib,'actions':entries}
        (out/'crest-manifest.json').write_text(json.dumps(manifest,indent=2,ensure_ascii=False)+'\n')
        print(json.dumps(manifest,indent=2,ensure_ascii=False))

if __name__=='__main__':
    import argparse
    p=argparse.ArgumentParser();p.add_argument('--game-data',type=Path,default=DATA);p.add_argument('--output',type=Path,default=ASSETS)
    p.add_argument('--profile',choices=PROFILES)
    a=p.parse_args();Renderer(a.game_data).build(a.output,a.profile)
