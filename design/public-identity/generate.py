#!/usr/bin/env python3
"""Rebuild repository SVG identity; add --png for Inkscape raster exports.

python3 design/public-identity/generate.py --project exoboot --png
Requires fonttools and Work Sans 400/700; --font-dir selects the font directory.
The generator is shared byte-for-byte across the two project repositories.
"""
from __future__ import annotations
import argparse
import html
import json
from pathlib import Path
import shutil
import subprocess
from fontTools.ttLib import TTFont
from fontTools.pens.svgPathPen import SVGPathPen

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "docs/assets/brand"
FONT_DIR = Path(__file__).resolve().parent / "fonts"
TOKENS = {
    "dark": {"bg":"#0A0E15","panel":"#141D29","line":"#293749","text":"#E4EAF2","muted":"#9DAFC3","exo":"#65CFFF","skr":"#8DE1D3","secondary":"#BCAFE8","warning":"#F0C79F"},
    "light": {"bg":"#F1F4F8","panel":"#FFFFFF","line":"#B7C6D6","text":"#172536","muted":"#485E76","exo":"#14678D","skr":"#236B60","secondary":"#66519A","warning":"#82511A"},
}
EXO_PATHS = ("M0 0H34L84 50 34 100H0L50 50Z","M50 0H84L134 50 84 100H50L100 50Z")
SKR_PATHS = ("M24 0H128L100 28H48L24 52H0V24Z","M104 108H0L28 80H80L104 56H128V84Z")
FONTS = {}
WRITTEN = []
def esc(s): return html.escape(str(s),quote=True)

def text(s,x,y,size=24,fill="#E4EAF2",weight=400,spacing=0,anchor="start"):
    """Font outlines stabilize GitHub rasterization; editable text lives here."""
    font=FONTS[weight];scale=size/font["head"].unitsPerEm
    cmap,glyphs=font.getBestCmap(),font.getGlyphSet();adv=font["hmtx"].metrics
    width=sum(adv[cmap.get(ord(c),".notdef")][0]*scale+spacing for c in s)-(spacing if s else 0)
    start=x-(width if anchor=="end" else width/2 if anchor=="middle" else 0)
    pieces=[];pos=0
    for c in s:
        g=cmap.get(ord(c),".notdef");pen=SVGPathPen(glyphs);glyphs[g].draw(pen);d=pen.getCommands()
        if d: pieces.append(f'<path d="{d}" transform="translate({pos:.3f},0)"/>')
        pos+=adv[g][0]+spacing/scale
    return f'<g aria-label="{esc(s)}" fill="{fill}" transform="translate({start:.3f},{y}) scale({scale:.6f},-{scale:.6f})">'+"".join(pieces)+"</g>"

def rect(x,y,w,h,fill,stroke=None,r=0,dash=None):
    return f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{r}" fill="{fill}"'+(f' stroke="{stroke}" stroke-width="1.5"' if stroke else '')+(f' stroke-dasharray="{dash}"' if dash else '')+'/>'
def line(x1,y1,x2,y2,c,width=2,dash=None):
    return f'<path d="M{x1} {y1}L{x2} {y2}" fill="none" stroke="{c}" stroke-width="{width}"'+(f' stroke-dasharray="{dash}"' if dash else '')+'/>'
def arrow(x1,y1,x2,y2,c,dash=None):
    import math
    a=math.atan2(y2-y1,x2-x1);l=9
    p1=(x2-l*math.cos(a-.48),y2-l*math.sin(a-.48));p2=(x2-l*math.cos(a+.48),y2-l*math.sin(a+.48))
    return line(x1,y1,x2,y2,c,2,dash)+f'<path d="M{p1[0]:.1f} {p1[1]:.1f}L{x2} {y2}L{p2[0]:.1f} {p2[1]:.1f}" fill="none" stroke="{c}" stroke-width="2"/>'
def elbow(points,c,dash=None):
    d="M"+"L".join(f"{x} {y}" for x,y in points);x1,y1=points[-2];x2,y2=points[-1]
    return f'<path d="{d}" fill="none" stroke="{c}" stroke-width="2"'+(f' stroke-dasharray="{dash}"' if dash else '')+'/>'+arrow(x1+(x2-x1)*.92,y1+(y2-y1)*.92,x2,y2,c)
def mark(project,x,y,scale,p,mono=False):
    paths=EXO_PATHS if project=="exoboot" else SKR_PATHS
    colors=[p["exo"]]*2 if project=="exoboot" else [p["skr"],p["exo"]]
    if mono: colors=[p["text"]]*2
    return f'<g transform="translate({x},{y}) scale({scale})">'+"".join(f'<path fill="{c}" d="{d}"/>' for c,d in zip(colors,paths))+"</g>"
def svg(w,h,title,description,parts,p):
    return f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}" role="img" aria-labelledby="title desc"><title id="title">{esc(title)}</title><desc id="desc">{esc(description)}</desc>'+rect(0,0,w,h,p["bg"])+"".join(parts)+"</svg>\n"
def save(name,content):
    p = OUT/name
    p.write_text(content,encoding="utf-8")
    WRITTEN.append(p)
def tag(s,x,y,p,color=None): return text(s,x,y,15,color or p["muted"],700,1.5)
def header(title,sub,p,w=1440):
    return [tag("EXOBOOT × SKRILLEX",64,54,p),text(title,64,112,38,p["text"],700),text(sub,64,151,20,p["muted"]),line(64,182,w-64,182,p["line"],1)]
def box(x,y,w,h,title,lines,p,accent=None,label=None,dashed=False):
    c=accent or p["line"];parts=[rect(x,y,w,h,p["panel"],c,8,"7 6" if dashed else None)];ty=y+36
    if label: parts.append(tag(label,x+24,ty,p,accent));ty+=37
    parts.append(text(title,x+24,ty,25,p["text"],700));ty+=34
    for s in lines: parts.append(text(s,x+24,ty,18,p["muted"]));ty+=27
    return "".join(parts)

def banner(project,theme):
    p=TOKENS[theme];name=project.capitalize();acc=p["exo" if project=="exoboot" else "skr"]
    eyebrow="BOOT · RECOVERY · HARDWARE" if project=="exoboot" else "DYNAMIC BINARY TRANSLATION"
    sub="Nintendo Switch boot & recovery" if project=="exoboot" else "x86-64 → ARM64 machine-code translation"
    parts=[rect(80,61,28,4,acc),tag(eyebrow,128,70,p),text(name,73,255,152,p["text"],700),text(sub,80,319,31,p["muted"]),text("Companion · Zephyr · ExoUI · Skrillex" if project=="exoboot" else "Guest semantics. Native execution. A small core.",80,361,22,p["muted"])]
    parts += [line(1056,84,1056,362,p["line"],1),mark(project,1162,125,2.1,p),line(80,410,1520,410,p["line"],1),tag("MIRBI / GARYU-TT",80,447,p),text("OPEN SOURCE SYSTEM SOFTWARE",1520,447,15,p["muted"],700,1.5,"end")]
    return svg(1600,480,name+" banner",sub+". Shared ecosystem identity; original vector artwork.",parts,p)
def logo(project,theme):
    p=dict(TOKENS["dark" if theme=="mono" else theme]);mono=theme=="mono"
    content=f'<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512" viewBox="0 0 512 512" role="img" aria-labelledby="title desc"><title id="title">{project.capitalize()} mark</title><desc id="desc">'+("The original Exoboot double chevron geometry." if project=="exoboot" else "Two angular instruction ribbons: one semantic operation, two machine encodings.")+"</desc>"
    return content+mark(project,82 if project=="exoboot" else 90,126 if project=="exoboot" else 116,2.6,p,mono)+"</svg>\n"
def social(project):
    p=TOKENS["dark"];name=project.capitalize();acc=p["exo" if project=="exoboot" else "skr"]
    parts=[rect(64,57,28,4,acc),tag("EXOBOOT × SKRILLEX",112,66,p),text(name,57,265,139,p["text"],700),mark(project,956,136,1.75,p),text("Nintendo Switch" if project=="exoboot" else "x86-64 → ARM64",64,352,43,p["text"]),text("Boot & recovery. Shared tools. Guest experiments." if project=="exoboot" else "Dynamic binary translation with explicit machine semantics.",64,402,25,p["muted"]),line(64,498,1216,498,p["line"],1),tag("OPEN SOURCE SYSTEM SOFTWARE",64,548,p),text("by Mirbi / Garyu-tt",1216,548,21,p["muted"],400,0,"end"),text("Hekate / Nyx foundation" if project=="exoboot" else "A small translation core; an ambitious hardware target.",64,589,18,p["muted"])]
    return svg(1280,640,name+" social preview","Public project card. No performance or compatibility claim is implied.",parts,p)

def exoboot_arch(theme):
    p=TOKENS[theme];parts=header("A boot foundation, shared tools, explicit boundaries","Architecture overview · implementation and integration have different evidence levels",p)
    parts += [box(64,233,355,180,"Exoboot",["Hekate / Nyx foundation","Boot selection · device services","Storage and recovery tools"],p,p["exo"],"BOOT & RECOVERY"),box(505,233,390,180,"Windows Companion",["Native C++ desktop client","Read and act through MEAPI","Versioned application / firmware"],p,p["exo"],"CLIENT · OPEN UI PRS"),box(981,233,395,180,"Skrillex",["x86-64 guest execution","AArch64 translation runtime","Physical Linux experiments"],p,p["skr"],"EXPERIMENTAL INTEGRATION")]
    parts += [arrow(419,310,505,310,p["exo"]),text("MEAPI",462,289,15,p["muted"],700,0,"middle"),elbow([(242,413),(242,458),(1178,458),(1178,413)],p["skr"]),text("boot / handoff path",942,448,16,p["muted"],400,0,"middle")]
    parts += [box(64,526,355,157,"Recovery policy",["A/B journal · inactive-slot staging","Activation and confirmation","Forced-failure rollback: unqualified"],p,p["warning"]),box(505,526,390,157,"ExoUI",["Shared native UI components","Separate library, in integration","Existing apps evolve incrementally"],p,p["secondary"],dashed=True),box(981,526,395,157,"Zephyr",["Project runtime / UI modules","Shared navigation direction","Running-OS overlay: pending"],p,p["secondary"],dashed=True)]
    parts += [arrow(242,526,242,413,p["line"]),arrow(700,526,700,413,p["secondary"],"6 5"),line(895,604,981,604,p["secondary"],2,"6 5"),line(64,724,1376,724,p["line"],1),text("Solid: existing code or recorded experiment. Dashed: shared integration work. See the status ledger for qualified revisions.",64,758,18,p["muted"]),text("Zephyr here is this ecosystem's project runtime; it is not the Zephyr RTOS.",64,791,18,p["muted"])]
    return svg(1440,832,"Exoboot architecture","Exoboot boot and recovery connect to native Companion via MEAPI and to Skrillex experiments. ExoUI and the project Zephyr runtime remain in integration. Automatic forced-failure rollback has not been qualified.",parts,p)

def skrillex_arch(theme):
    p=TOKENS[theme];parts=header("A small core with explicit machine semantics","Implemented translation pipeline · paths and profiles have different coverage",p)
    cols=[(64,278),(422,278),(780,278),(1138,238)]
    data=[("Guest front end",["x86-64 instruction bytes","Bounded decode + lifting"],"source/x64_lift.c"),("Typed USIR",["Registers · flags · memory","Conservative optimization"],"usir.c / usir_opt.c"),("Native code",["AArch64 emitter","Executable code boundary"],"aarch64_emit.c / native_code.c"),("Host CPU",["Native execution","AArch64 state"],"qualified native paths")]
    for (x,w),(title,rows,foot) in zip(cols,data):
        parts.append(box(x,240,w,174,title,rows,p,p["skr"]))
        parts.append(text(foot,x+24,391,14,p["muted"]))
    for x1,x2 in [(342,422),(700,780),(1058,1138)]:parts.append(arrow(x1,320,x2,320,p["skr"]))
    parts += [box(64,490,456,154,"Dispatcher & machine",["PC / state · RAM / MMIO · paging","Hosted cache; profile-specific limits","source/x64_run.c · machine.c · x64_mmu.c"],p,p["exo"]),box(602,490,374,154,"Reference execution",["USIR differential checks","Fallback is execution-path specific","Not every instruction is JIT compiled"],p,p["secondary"]),box(1058,490,318,154,"Device boundary",["VirtIO block in main","Net / input / GPU in P1 drafts","Guest desktop: not qualified"],p,p["warning"])]
    parts += [elbow([(560,414),(560,459),(789,459),(789,490)],p["secondary"]),elbow([(291,490),(291,455),(203,455),(203,414)],p["exo"]),elbow([(291,644),(291,670),(1217,670),(1217,644)],p["line"])]
    parts += [line(64,694,1376,694,p["line"],1),text("Thin means limited responsibility. An internal IR, correctness helpers and native host services still have a role.",64,731,21,p["text"]),text("Hosted and heapless bare-metal profiles differ: the fixed heapless profile deliberately omits the optimizer and cache.",64,769,18,p["muted"]),text("Main-tree source anchors are shown above. Additional instruction and device support lives in open integration PRs.",64,804,18,p["muted"])]
    return svg(1440,848,"Skrillex architecture","Guest x86-64 bytes are lifted to typed USIR, optionally optimized, emitted as AArch64 and executed behind a native boundary. The dispatcher owns state, memory and profile-specific caching. A reference executor supports differential checks; not every instruction is JIT compiled.",parts,p)

def translation(theme):
    p=TOKENS[theme];parts=header("Preserve the operation. Change the encoding.","An illustrative register move · schematic, not a disassembly captured from a benchmark",p)
    parts += [tag("01 / X86-64 BYTES",64,242,p,p["exo"]),tag("02 / SEMANTICS",542,242,p,p["secondary"]),tag("03 / AARCH64 OUTPUT",1020,242,p,p["skr"])]
    for i,b in enumerate(["48","89","D8"]):
        parts += [rect(64+i*102,275,86,73,p["panel"],p["line"],6),text(b,107+i*102,322,31,p["exo"],700,0,"middle")]
    parts += [text("mov rax, rbx",64,398,32,p["text"],700),text("Variable-length guest encoding",64,437,19,p["muted"]),arrow(393,315,480,315,p["exo"])]
    parts += [rect(542,275,356,193,p["panel"],p["secondary"],8),text("read guest RBX",568,321,25,p["text"]),text("write guest RAX",568,360,25,p["text"]),text("preserve unrelated state",568,416,19,p["muted"]),arrow(924,315,995,315,p["skr"])]
    for i in range(4):
        parts += [rect(1020+i*81,275,73,73,p["panel"],p["line"],6),text("8 bits",1056+i*81,320,18,p["skr"],700,0,"middle")]
    parts += [text("A64 register move",1020,398,28,p["text"],700),text("Fixed 32-bit instruction encoding",1020,437,19,p["muted"])]
    parts += [rect(64,532,1312,137,p["panel"],p["line"],8),tag("THE RUNTIME DOES THE REST",90,570,p),text("Decode boundaries → typed IR → register/state mapping → native code → validated machine state",90,616,23,p["text"]),line(64,711,1376,711,p["line"],1),text("The exact host registers, helper calls and instruction count depend on the execution profile and code being translated.",64,748,18,p["muted"]),text("This example expresses the semantics of MOV; it does not assert a universal one-to-one translation or performance ratio.",64,783,18,p["muted"])]
    return svg(1440,824,"Instruction translation example","Illustrative x86-64 MOV RAX,RBX encoded 48 89 D8. Its register-copy semantics are represented explicitly and lowered to an AArch64 move under a chosen register and state mapping. This is a schematic, not recorded disassembly.",parts,p)

def ecosystem(theme):
    p=TOKENS[theme];parts=header("One ecosystem. A measured path to a guest OS.","S27 physical result · the ARM64 host is part of this experiment",p)
    parts += [tag("PHYSICAL NINTENDO SWITCH LITE",64,234,p,p["exo"]),rect(64,260,1312,278,"none",p["line"],12)]
    parts += [box(94,291,253,180,"Exoboot",["Known-good A slot","Boots the host path"],p,p["exo"],"01 / BOOT"),box(416,291,263,180,"L4T ARM64",["Temporary RAM host","Native hardware services"],p,p["exo"],"02 / HOST"),box(748,291,263,180,"Skrillex",["Native AArch64 runtime","x86-64 guest execution"],p,p["skr"],"03 / TRANSLATE"),box(1080,291,266,180,"Linux x86-64",["Diagnostic initramfs","/init + interactive shell"],p,p["skr"],"04 / GUEST")]
    for a,b in [(347,416),(679,748),(1011,1080)]:parts.append(arrow(a,381,b,381,p["muted"]))
    parts += [text("Recorded physical milestone · experimental integration revisions · not a general distribution compatibility claim",94,510,18,p["muted"])]
    parts += [box(64,589,623,138,"Next: unchanged distribution userspace",["Complete ISA behavior → stock userland → KDE Plasma","Guest desktop and hardware acceleration still need acceptance"],p,p["warning"],dashed=True),box(753,589,623,138,"Long term: Exodus",["A broader system direction built on validated components","Direct bare-metal guest execution remains a separate target"],p,p["secondary"],dashed=True),line(64,769,1376,769,p["line"],1),text("S27 evidence: Exoboot PR #284 · Skrillex PR #1668. See STATUS.md for exact revisions and later experiments.",64,807,18,p["muted"])]
    return svg(1440,848,"Exoboot and Skrillex physical experiment","Verified S27 path on Switch Lite: Exoboot A slot to L4T ARM64 RAM host to native AArch64 Skrillex to diagnostic x86-64 Linux init and interactive shell. Unchanged distribution userspace, KDE, guest hardware acceleration and direct bare-metal execution remain separate acceptance targets.",parts,p)

def main():
    global FONT_DIR,FONTS
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project",choices=("exoboot","skrillex"),default=ROOT.name)
    parser.add_argument("--font-dir",type=Path,default=FONT_DIR)
    parser.add_argument("--png",action="store_true",help="Export banner/social/diagram PNGs with Inkscape")
    args=parser.parse_args();FONT_DIR=args.font_dir
    FONTS={400:TTFont(FONT_DIR/"WorkSans_400Regular.ttf"),700:TTFont(FONT_DIR/"WorkSans_700Bold.ttf")}
    OUT.mkdir(parents=True,exist_ok=True)
    for theme in ("dark","light"):
        save(f"{args.project}-banner-{theme}.svg",banner(args.project,theme))
        save(f"{args.project}-logo-{theme}.svg",logo(args.project,theme))
        save(f"{args.project}-architecture-{theme}.svg",exoboot_arch(theme) if args.project=="exoboot" else skrillex_arch(theme))
        save(f"ecosystem-{theme}.svg",ecosystem(theme))
        if args.project=="skrillex":save(f"translation-{theme}.svg",translation(theme))
    save(f"{args.project}-logo-mono.svg",logo(args.project,"mono"))
    save(f"{args.project}-social.svg",social(args.project))
    (ROOT/"design/public-identity/tokens.json").write_text(json.dumps({"schema":"exoboot-skrillex-public-identity/1","palette_provenance":"Exoboot design/exoboot-ui-r02/tokens.json at b0737db613d491d8c71fb6db922cc891b322c5c5","themes":TOKENS,"font":"Work Sans 400 / 700; outlined SVG text","font_license":"SIL OFL 1.1; see FONT-LICENSE.txt","spacing":[8,16,24,32,48,64,80],"exoboot_original_paths":EXO_PATHS,"skrillex_instruction_ribbons":SKR_PATHS},indent=2)+"\n")
    if (FONT_DIR/"OFL.txt").exists():shutil.copyfile(FONT_DIR/"OFL.txt",ROOT/"design/public-identity/FONT-LICENSE.txt")
    if args.png:
        for f in sorted(WRITTEN):
            if f.stem.endswith("-mono") or "-logo-" in f.stem: continue
            width=1280 if f.stem.endswith("-social") else 1600 if "-banner-" in f.stem else 1440
            subprocess.run(["inkscape",str(f),f"--export-filename={f.with_suffix('.png')}",f"--export-width={width}"],check=True,capture_output=True)

if __name__=="__main__":main()
