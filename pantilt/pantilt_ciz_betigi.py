# JARVIS pan-tilt: 2x SG90 + XIAO ESP32S3 Sense. Cizer, parcalari oturtur, cakisma + hareket testi yapar,
# STL / F3D / ekran goruntusu cikarir. Eksenler: X sag, Y ileri (kamera bakisi), Z yukari, mm.
import math, os
OUT = os.path.dirname(os.path.abspath(__file__))  # bu betigin klasoru
STEP = os.path.join(OUT, 'seeed_cad', 'sense_3d', 'Seeed Studio XIAO-ESP32-S3-Sense.step')

# ============================ PARAMETRELER (mm) ============================
# SG90 (TowerPro resmi tablo: A30.3 B22.7 C27 D12.2 E32.3 F17; Luxorparts: 22.8 x 12.4, E32, F15.6, C26.7)
SB, SD = 22.75, 12.5      # kullanicinin SG90-Servo.stl olcumu; eski: 23.1, 12.4       # yuva icin en buyuk yayimlanmis govde boyu / eni (servodatabase 23.1, Luxor 12.4)
SE, SF, SC, SA = 32.25, 16.0, 26.75, 29.75   # STL: kulak boyu, tabandan kulak alti, gobek ustu, mil ucu; eski: 32.3, 17.0, 27.0, 30.3   # kulak boyu, tabandan kulak alti, disli ustu, mil ucu (TowerPro)
STT = 2.5                 # kulak kalinligi (kernelCAD topluluk referansi)  -> DOGRULA
SOFF = 5.625                # mil ekseninin govde merkezine uzakligi (ledalert topluluk modeli) -> DOGRULA
HOLE_MIN, HOLE_MAX = 13.73, 14.53   # STL: delik merkezi 14.13 (aralik 28.26), +-0.4 yarik; eski: 13.3, 14.7   # vida deligi merkez uzakligi araligi (27.2..28.5 mm araligini kapsar /2 + pay)
# Kol (horn), ledalert topluluk modeli -> DOGRULA
HUB_R, HUB_H, ARM_T, ARM_L, SEAT = 3.35, 3.8, 1.4, 16.0, 0.3
# Bosluk paylari (buildcad / Mandarin3D / Loftsmith, 0.4 nozul, kenar basi)
CLR_SLIDE = 0.20          # servo cebi
CLR_TURN = 0.30           # kol gobegi deligi
PILOT_R = 0.8             # M2 sac vidasi icin pilot (1.6 mm)
Z_T = 48.0                # tilt ekseni yuksekligi
BASE_H, FLOOR = 20.0, 2.5
X_W = -6.7                # tilt servosu kulaklarinin dayandigi duvar yuzu (X)
WALL_T, PT = 4.0, 4.0     # duvar ve tabla kalinligi
HP_T = 4.0                # kamera kafasi kol plakasi kalinligi
# --- Uzun OV5640 AF (Seeed urun sayfasindaki resmi cizim MJY50AF-F3M-V1) ---
CAM, CAM_H, LENS_D, FOV = 8.5, 5.5, 4.7, 73.0   # modul kenari, toplam yukseklik, mercek, en genis gorus acisi
FPC_L, FPC_W = 70.5, 6.0                           # serit toplam boy (modul ustunden uca), genislik
CAM_CLR = 0.12            # modul cebi (sikica oturma 0.10-0.15)
LIP = 1.2                 # on dudak kalinligi
WALL_C = 1.5              # kamera cercevesi duvari
# --- Sogutucular (Seeed parca listesi: 14x14x7 mm ve 7x6x7 mm) ---
HS, HS_H, HS_CLR = 9.0, 7.1, 0.5    # kullanici olcumu: kamera sogutucusu 9x9x7.1   # kameranin arkasindaki buyuk sogutucu ve hava payi
# --- XIAO ESP32S3 Sense kart (Seeed resmi STEP olcumu) ---
PCB_T = 1.25              # ana kart kalinligi (STEP: y -0.25..1.0)
PCB_X0, PCB_X1 = -8.673, 12.282   # kisa kenarlar (anten ucu / USB ucu), yerel x
PCB_Z0, PCB_Z1 = -15.0, 2.78      # uzun kenarlar, yerel z
LEDGE = 1.0               # kisa kenarlarda karta temas eden raf/oluk derinligi
GROOVE_CLR = 0.15         # oluk payi (kenar basi)
KS_H = 7.0                # kart arkasi sogutucu yuksekligi (Seeed: 14x14x7, 7x6x7)
KS_OVER = 0.0             # kullanici: kart 21.2, sogutucular toplam 20.0 -> sogutucular kart icinde kalir, tasma yok
USB_W, USB_H, USB_L = 8.94, 4.20, 1.53   # STEP: USB-C kabuk genislik/yukseklik/karttan tasma
USB_CLR = 0.10            # USB kabuk yuvasi (sikica)
FLOOR_B = 2.0             # kart bolmesi tabani
WIRE_GAP = 4.6            # kart uzun kenari ile duvar arasi (lehimli kablolar icin)
# ===========================================================================

T = adsk.fusion.TemporaryBRepManager.get()
design = None
def P(x, y, z): return adsk.core.Point3D.create(x / 10, y / 10, z / 10)
def V(x, y, z): return adsk.core.Vector3D.create(x, y, z)
def box(x0, x1, y0, y1, z0, z1):
    x0, x1 = sorted((x0, x1)); y0, y1 = sorted((y0, y1)); z0, z1 = sorted((z0, z1))
    o = adsk.core.OrientedBoundingBox3D.create(P((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2), V(1, 0, 0), V(0, 1, 0),
                                               (x1 - x0) / 10, (y1 - y0) / 10, (z1 - z0) / 10)
    return T.createBox(o)
def cyl(a, b, r): return T.createCylinderOrCone(P(*a), r / 10, P(*b), r / 10)
def add(a, b): T.booleanOperation(a, b, adsk.fusion.BooleanTypes.UnionBooleanType); return a
def cut(a, b): T.booleanOperation(a, b, adsk.fusion.BooleanTypes.DifferenceBooleanType); return a
def rrect(x0, x1, y0, y1, z0, z1, r):
    b = box(x0 + r, x1 - r, y0, y1, z0, z1); add(b, box(x0, x1, y0 + r, y1 - r, z0, z1))
    for cx in (x0 + r, x1 - r):
        for cy in (y0 + r, y1 - r): add(b, cyl((cx, cy, z0), (cx, cy, z1), r))
    return b
def slot_x_vert(xa, xb, y, r, z0, z1):   # X boyunca uzanan, dikey delikli yarik
    s = cyl((xa, y, z0), (xa, y, z1), r); add(s, cyl((xb, y, z0), (xb, y, z1), r)); add(s, box(xa, xb, y - r, y + r, z0, z1)); return s
def slot_y_horz(ya, yb, z, r, x0, x1):   # Y boyunca uzanan, X yonunde delikli yarik
    s = cyl((x0, ya, z), (x1, ya, z), r); add(s, cyl((x0, yb, z), (x1, yb, z), r)); add(s, box(x0, x1, ya, yb, z - r, z + r)); return s
def gusset_xz(x0, sx, y0, y1, z0, s):    # duvar dibine ucgen destek (x0'dan sx yonunde)
    xa, xb = (x0, x0 + s) if sx > 0 else (x0 - s, x0)
    g = box(xa, xb, y0, y1, z0, z0 + s)
    u = (sx / math.sqrt(2), 0, 1 / math.sqrt(2))
    mx, mz = x0 + sx * s / 2, z0 + s / 2
    c = P(mx + u[0] * 6, (y0 + y1) / 2, mz + u[2] * 6)
    o = adsk.core.OrientedBoundingBox3D.create(c, V(*u), V(0, 1, 0), 1.2, (y1 - y0 + 2) / 10, 3.0)
    return cut(g, T.createBox(o))
def mat_cols(cx, cy, cz, t):  # sutunlar = yerel eksenlerin dunyadaki karsiligi, t = oteleme (mm)
    m = adsk.core.Matrix3D.create()
    for c, v in enumerate((cx, cy, cz)):
        for r in range(3): m.setCell(r, c, v[r])
    for r in range(3): m.setCell(r, 3, t[r] / 10)
    return m
def tb(body, m): T.transform(body, m); return body

# ---------- referans SG90 (yerel: x boy (mil tarafi +), y en, z yukari, orijin govde alt merkezi) ----------
def sg90():
    hb = 22.5                                     # STL: govde ustu
    b = box(-SB / 2, SB / 2, -SD / 2, SD / 2, 0, hb)
    add(b, box(-SE / 2, SE / 2, -SD / 2, SD / 2, SF, SF + STT))
    add(b, cyl((SOFF, 0, hb - 0.01), (SOFF, 0, SC), 5.75))   # STL: buyuk gobek r5.75
    add(b, cyl((0, 0, hb - 0.01), (0, 0, SC), 2.87))         # STL: kucuk tumsek r2.87
    add(b, cyl((SOFF, 0, SC - 0.01), (SOFF, 0, SA), 2.47))  # STL: mil O4.93
    return b
def horn(double):   # yerel: z ekseni = mil, orijin = kol oturma yuzu, kol +x (cift ise +-x)
    h = cyl((0, 0, 0), (0, 0, HUB_H), HUB_R)
    add(h, box(0 if not double else -ARM_L, ARM_L, -2.5, 2.5, 0, ARM_T))
    add(h, cyl((ARM_L, 0, 0), (ARM_L, 0, ARM_T), 2.0))
    if double: add(h, cyl((-ARM_L, 0, 0), (-ARM_L, 0, ARM_T), 2.0))
    return h


# ---------- belge ----------
for d in list(app.documents):
    if d.name.startswith('XIAO Sense olcum') or d.name.startswith('JARVIS pan-tilt'): d.close(False)
doc = app.documents.add(adsk.core.DocumentTypes.FusionDesignDocumentType)
design = adsk.fusion.Design.cast(app.activeProduct)
design.designType = adsk.fusion.DesignTypes.DirectDesignType
root = design.rootComponent
def part(name, body):
    occ = root.occurrences.addNewComponent(adsk.core.Matrix3D.create())
    occ.component.name = name
    occ.component.bRepBodies.add(body)
    return occ

z_bot = BASE_H - SF
pan_seat = z_bot + SC + SEAT
pb = pan_seat + ARM_T
B2, D2 = SB / 2 + CLR_SLIDE, SD / 2 + CLR_SLIDE
HP0 = X_W + (SC - SF) + SEAT + ARM_T
HP1 = HP0 + HP_T

# ---- kart yerlesimi: duz, sogutucular ASAGI, genisleme karti YUKARI; USB +X duvarindan disari ----
X_ANT = 13.5                                   # anten ucu kisa kenari (dunya X)
TX = X_ANT - PCB_X0
TY = (PCB_Z0 + PCB_Z1) / 2                     # kart ortasi Y=0
Z_BACK = FLOOR_B + KS_H                        # kart arka yuzu: sogutucular tabana oturur
TZ = Z_BACK + 0.25
X_USB = PCB_X1 + TX
HALF_W = (PCB_Z1 - PCB_Z0) / 2
M_BOARD = mat_cols((1, 0, 0), (0, 0, 1), (0, -1, 0), (TX, TY, TZ))
YI = HALF_W + WIRE_GAP                         # bolme ic yari genisligi
X_OUT = X_USB + 1.53 + 0.2                     # USB ucu (STEP 13.81) + 0.2 -> dis duvar

# ---------- TABAN ----------
base = rrect(-24, X_OUT, -YI - 2.5, YI + 2.5, 0, BASE_H, 4)
cut(base, box(-SOFF - B2, -SOFF + B2, -D2, D2, FLOOR, BASE_H + 1))
for s in (-1, 1):
    cut(base, slot_x_vert(-SOFF + s * HOLE_MIN, -SOFF + s * HOLE_MAX, 0, PILOT_R, BASE_H - 10, BASE_H + 1))
cut(base, box(-SOFF + B2 - 1, X_ANT - KS_OVER, -2.5, 2.5, FLOOR, 8))           # servo kablosu bolmeye
# kart bolmesi: karta arkadan HIC dokunulmaz (sogutucular kenardan tasiyor).
# Tasima: sogutucular tabana oturur, USB-C kabugu ustten acik U yuvaya girer, anten ucu duvara dayanir.
cut(base, box(X_ANT - KS_OVER - 0.3, X_USB + KS_OVER + 0.3, -YI, YI, FLOOR_B, Z_BACK + 0.1))   # sogutucu katmani
cut(base, box(X_ANT - 0.6, X_USB + 0.3, -YI, YI, Z_BACK + 0.1, BASE_H + 1))                    # kart katmani
add(base, box(X_ANT - 1.6, X_ANT - 0.3, -YI, YI, Z_BACK + 0.1, 13.9))                          # anten ucu dayanma duvari (genisleme karti altinda kalir)
if KS_OVER > 0: cut(base, box(X_ANT - KS_OVER - 0.3, X_ANT - 0.3, -YI, YI, FLOOR_B, Z_BACK + 0.1))
shell_z0 = TZ + 0.01                                                                          # STEP: kabuk alti y=0.01
cut(base, box(X_USB, X_OUT + 1, -(USB_W / 2 + USB_CLR), USB_W / 2 + USB_CLR, shell_z0 - USB_CLR, BASE_H + 1))  # ustten acik USB U yuvasi
for s in (-1, 1):
    cut(base, box(X_ANT + 5, X_USB - 5, s * YI - 3 * s, s * (YI + 3), 12, BASE_H + 1))   # kablo cikis cebi
    for x in range(int(X_ANT + 4), int(X_USB - 4), 4):
        cut(base, box(x, x + 2, s * YI - 3 * s, s * (YI + 3), FLOOR_B + 1.5, Z_BACK - 1.0))  # havalandirma
for (x, y) in ((-20, 11.5), (-20, -11.5), (8.5, 11.5), (8.5, -11.5)):
    cut(base, cyl((x, y, -1), (x, y, BASE_H + 1), 1.7))
    cut(base, cyl((x, y, BASE_H - 3.5), (x, y, BASE_H + 1), 3.25))

# ---------- PAN TABLASI + TILT DUVARI (onceki ile ayni) ----------
plate = rrect(X_W - WALL_T - 6.5, 4.5, -22, 18, pb, pb + PT, 3)
cut(plate, cyl((0, 0, pb - 1), (0, 0, pb + PT + 1), HUB_R + CLR_TURN))
for y in (-12, -8, 8, 12): cut(plate, cyl((0, y, pb - 1), (0, y, pb + PT + 1), PILOT_R))
wall_top = Z_T + D2 + 3.5
add(plate, box(X_W - WALL_T, X_W, -22, 11, pb + PT - 0.01, wall_top))
cut(plate, box(X_W - WALL_T - 1, X_W + 1, -SOFF - B2, -SOFF + B2, Z_T - D2, Z_T + D2))
for s in (-1, 1):
    ya, yb = sorted((-SOFF + s * HOLE_MIN, -SOFF + s * HOLE_MAX))
    cut(plate, slot_y_horz(ya, yb, Z_T, PILOT_R, X_W - WALL_T - 1, X_W + 1))
for (y0, y1) in ((-22, -19.6), (8.6, 11)):
    add(plate, gusset_xz(X_W, 1, y0, y1, pb + PT - 0.01, 6))
    add(plate, gusset_xz(X_W - WALL_T, -1, y0, y1, pb + PT - 0.01, 6))

# ---------- KAMERA KAFASI: yuvarlak "goz" govdesi + vidali arka kapak ----------
# Sabitleme: modul one (dudaga), sogutucu module, kapak sogutucuya bastirir; 2x M2 vida.
HR = 8.6                                       # govde yaricapi (9x9 sogutucu kosegeni 6.36 + pay + duvar)
yF = 5.0                                       # mercek on yuzu
cam_back = yF - CAM_H
hs_back = cam_back - HS_H                      # sogutucu kanat uclari
CAP_T, RIB = 1.6, 0.4                          # kapak kalinligi, ezilme kaburgasi (modul 5.5+-0.2 toleransini alir)
SCR_R = 6.75                                   # M2 vida ekseni (govde merkezinden, +-X)
cx = HP1 + HR - 1.0                            # govde kol plakasina 1 mm gomulu
# kol: gobek diski + horn delikleri icin ust dil, yuvarlatilmis
head = cyl((HP0, 0, Z_T), (HP1, 0, Z_T), HR)
add(head, box(HP0, HP1, -4.0, 4.0, Z_T, Z_T + 14.5))
add(head, cyl((HP0, 0, Z_T + 14.5), (HP1, 0, Z_T + 14.5), 4.0))
cut(head, cyl((HP0 - 1, 0, Z_T), (HP1 + 1, 0, Z_T), HUB_R + CLR_TURN))
for dz in (8, 12): cut(head, cyl((HP0 - 1, 0, Z_T + dz), (HP1 + 1, 0, Z_T + dz), PILOT_R))
# govde + on cerceve halkasi
add(head, cyl((cx, hs_back, Z_T), (cx, yF + LIP, Z_T), HR))
add(head, cyl((cx, yF + LIP - 0.01, Z_T), (cx, yF + LIP + 1.0, Z_T), 5.0))
pk = CAM / 2 + CAM_CLR
cut(head, box(cx - pk, cx + pk, cam_back - 0.01, yF, Z_T - pk, Z_T + pk))              # modul cebi (onde dudak)
hk = HS / 2 + 0.4
cut(head, box(cx - hk, cx + hk, hs_back - 1, cam_back, Z_T - hk, Z_T + hk))            # sogutucu odasi (modul buradan girer)
r_in = LENS_D / 2 + 0.3
r_out = r_in + (LIP + 1.0) * math.tan(math.radians(FOV / 2 + 4))
cut(head, T.createCylinderOrCone(P(cx, yF - 0.01, Z_T), r_in / 10, P(cx, yF + LIP + 1.01, Z_T), r_out / 10))
cut(head, box(cx - (FPC_W / 2 + 0.3), cx + (FPC_W / 2 + 0.3), cam_back - 1.5, yF - 1.5, Z_T - HR - 1, Z_T - pk + 0.01))  # serit cikisi
for dx in (-2.6, 0, 2.6):                                                               # ust havalandirma
    cut(head, box(cx + dx - 0.6, cx + dx + 0.6, hs_back + 1.0, cam_back - 1.0, Z_T + hk - 0.1, Z_T + HR + 1))
for s in (-1, 1):
    cut(head, cyl((cx + s * SCR_R, hs_back - 1, Z_T), (cx + s * SCR_R, hs_back + 8, Z_T), PILOT_R))   # M2 pilot
# arka kapak
cap = cyl((cx, hs_back - CAP_T, Z_T), (cx, hs_back, Z_T), HR)
for dz in (-2.2, 2.2):
    add(cap, box(cx - 3.5, cx + 3.5, hs_back - 0.01, hs_back + RIB, Z_T + dz - 0.4, Z_T + dz + 0.4))   # ezilme kaburgalari
for s in (-1, 1):
    cut(cap, cyl((cx + s * SCR_R, hs_back - CAP_T - 1, Z_T), (cx + s * SCR_R, hs_back + 1, Z_T), 1.1))   # M2 gecis
for dz in (-3.6, 0, 3.6):
    cut(cap, box(cx - 3.2, cx + 3.2, hs_back - CAP_T - 1, hs_back + 1, Z_T + dz - 0.6, Z_T + dz + 0.6))  # kapak havalandirma
occ_base = part('Taban', base)
occ_plate = part('Pan tablasi', plate)
occ_head = part('Kamera kafasi', head)
occ_cap = part('Kamera kapagi', cap)
ref_pan = part('REF SG90 pan', tb(sg90(), mat_cols((1, 0, 0), (0, 1, 0), (0, 0, 1), (-SOFF, 0, z_bot))))
ref_panh = part('REF kol pan (cift)', tb(horn(True), mat_cols((0, 1, 0), (-1, 0, 0), (0, 0, 1), (0, 0, pan_seat))))
ref_tilt = part('REF SG90 tilt', tb(sg90(), mat_cols((0, 1, 0), (0, 0, 1), (1, 0, 0), (X_W - SF, -SOFF, Z_T))))
ref_tilth = part('REF kol tilt (tek)', tb(horn(False), mat_cols((0, 0, 1), (0, -1, 0), (1, 0, 0), (X_W - SF + SC + SEAT, 0, Z_T))))
ref_cam = part('REF OV5640 AF modul', box(cx - CAM / 2, cx + CAM / 2, cam_back, yF, Z_T - CAM / 2, Z_T + CAM / 2))
ref_hs = part('REF sogutucu kamera 9x9x7.1', box(cx - HS / 2, cx + HS / 2, hs_back, cam_back, Z_T - HS / 2, Z_T + HS / 2))
ref_fpc = part('REF serit kablo (ilk 15 mm)', box(cx - FPC_W / 2, cx + FPC_W / 2, cam_back, cam_back + 0.3, Z_T - CAM / 2 - 15, Z_T - CAM / 2))
ref_env = part('REF kart sogutucu zarfi', box(X_ANT - KS_OVER, X_USB + KS_OVER, -HALF_W, HALF_W, Z_BACK - KS_H, Z_BACK))
occ_x = root.occurrences.addNewComponent(adsk.core.Matrix3D.create())
occ_x.component.name = 'REF XIAO ESP32S3 Sense (Seeed STEP)'
app.importManager.importToTarget(app.importManager.createSTEPImportOptions(STEP), occ_x.component)
for o in list(occ_x.component.allOccurrences):
    if 'Camer Module' in o.component.name: o.deleteMe()     # kartla gelen kisa kamera yerine uzun OV5640 kullaniliyor
occ_x.transform2 = M_BOARD

def all_bodies(occ):
    res = list(occ.bRepBodies)
    def walk(o):
        for ch in o.childOccurrences:
            res.extend(list(ch.bRepBodies)); walk(ch)
    walk(occ)
    return res
GROUPS = {'Taban': occ_base, 'Pan tablasi': occ_plate, 'Kamera kafasi': occ_head, 'SG90 pan': ref_pan,
          'kol pan': ref_panh, 'SG90 tilt': ref_tilt, 'kol tilt': ref_tilth, 'OV5640': ref_cam,
          'kamera sogutucu': ref_hs, 'serit': ref_fpc, 'Kamera kapagi': occ_cap, 'kart sogutucu zarfi': ref_env, 'XIAO': occ_x}
IGNORE = {frozenset(('SG90 pan', 'kol pan')), frozenset(('SG90 tilt', 'kol tilt')),
          frozenset(('OV5640', 'serit')), frozenset(('kamera sogutucu', 'serit')), frozenset(('Kamera kapagi', 'kamera sogutucu'))}   # kaburga bilerek 0.4 mm bastirir
def interference(names):
    coll = adsk.core.ObjectCollection.create(); tag = {}
    for n in names:
        for b in all_bodies(GROUPS[n]):
            coll.add(b); tag[b.entityToken] = n
    inp = design.createInterferenceInput(coll)
    inp.areCoincidentFacesIncluded = False
    hits = {}
    for r in design.analyzeInterference(inp):
        a, b = tag.get(r.entityOne.entityToken, '?'), tag.get(r.entityTwo.entityToken, '?')
        if a == b or frozenset((a, b)) in IGNORE: continue
        vol = r.interferenceBody.volume * 1000 if r.interferenceBody else 0
        if vol < 0.001: continue
        k = tuple(sorted((a, b))); hits[k] = hits.get(k, 0) + vol
    return hits
fmt = lambda h: 'cakisma yok' if not h else '; '.join('%s x %s %.3f mm3' % (k[0], k[1], v) for k, v in h.items())
names = list(GROUPS)
ov = [r for r in design.analyzeInterference(design.createInterferenceInput(adsk.core.ObjectCollection.createWithArray(list(occ_cap.bRepBodies) + list(ref_hs.bRepBodies))))]
log('KAPAK BASKISI: kaburga-sogutucu ortusmesi %.2f mm3 (beklenen ~%.2f)' % (sum(r.interferenceBody.volume for r in ov) * 1000, 2 * 7 * 0.8 * RIB))
log('STATIK (ev konumu):', fmt(interference(names)))

MOVING_T = (occ_head, occ_cap, ref_tilth, ref_cam, ref_hs, ref_fpc)
MOVING_P = (occ_plate, ref_panh, ref_tilt) + MOVING_T
def set_pose(pan, tilt):
    Rt = adsk.core.Matrix3D.create(); Rt.setToRotation(math.radians(tilt), V(1, 0, 0), P(0, 0, Z_T))
    Rp = adsk.core.Matrix3D.create(); Rp.setToRotation(math.radians(pan), V(0, 0, 1), P(0, 0, 0))
    for o in MOVING_P:
        m = adsk.core.Matrix3D.create()
        if o in MOVING_T: m.transformBy(Rt)
        m.transformBy(Rp); o.transform2 = m
    return Rt, Rp
sweep = [n for n in names if n != 'serit']
free = []
for t in range(-90, 91, 15):
    set_pose(0, t); h = interference(sweep)
    log('TILT %+4d:' % t, 'serbest' if not h else fmt(h))
    if not h: free.append(t)
log('TILT serbest acilar:', free)
for p in (-90, -45, 45, 90):
    for t in (-45, 0, 45):
        set_pose(p, t); h = interference(sweep)
        log('PAN %+4d TILT %+4d:' % (p, t), 'serbest' if not h else fmt(h))

# ---- serit kablo boyu: kamera cikisindan kart konnektor agzina duz mesafe ----
Q = adsk.core.Point3D.create((-2.84 + TX) / 10, 0, (6.2 + TZ) / 10)          # JUSHUO konnektor agzi (STEP x=-2.84, y~6.2)
L_free = FPC_L - CAM - 4.0                                                    # modul ve konnektore giren uc disinda kalan
worst = 0; wp = None
for p in range(-90, 91, 15):
    for t in range(-60, 61, 15):
        Rt, Rp = set_pose(p, t)
        e = adsk.core.Point3D.create(cx / 10, (cam_back + 0.15) / 10, (Z_T - CAM / 2) / 10)
        e.transformBy(Rt); e.transformBy(Rp)
        d = e.distanceTo(Q) * 10
        if d > worst: worst, wp = d, (p, t)
set_pose(0, 0)
log('SERIT: serbest boy %.1f mm, en uzak duz mesafe %.1f mm (pan %+d, tilt %+d), pay %.1f mm' % (L_free, worst, wp[0], wp[1], L_free - worst))

for n, o in (('Taban', occ_base), ('Pan tablasi', occ_plate), ('Kamera kafasi', occ_head), ('Kamera kapagi', occ_cap)):
    bb = o.bRepBodies.item(0).boundingBox
    log('PARCA %-14s' % n, 'boyut %.1f x %.1f x %.1f mm' % ((bb.maxPoint.x - bb.minPoint.x) * 10, (bb.maxPoint.y - bb.minPoint.y) * 10,
        (bb.maxPoint.z - bb.minPoint.z) * 10), 'hacim %.1f cm3' % o.bRepBodies.item(0).volume)
log('kart arkasi Z=%.2f, kart X %.2f..%.2f, USB ucu %.2f, dis duvar %.2f, kamera merkezi X=%.1f' % (Z_BACK, X_ANT, X_USB, X_USB + 1.53, X_OUT, cx))

os.makedirs(os.path.join(OUT, 'stl'), exist_ok=True)
em = design.exportManager
for n, o in (('taban', occ_base), ('pan_tablasi', occ_plate), ('kamera_kafasi', occ_head), ('kamera_kapagi', occ_cap)):
    opt = em.createSTLExportOptions(o, os.path.join(OUT, 'stl', n + '.stl'))
    opt.meshRefinement = adsk.fusion.MeshRefinementSettings.MeshRefinementHigh
    em.execute(opt)
em.execute(em.createFusionArchiveExportOptions(os.path.join(OUT, 'jarvis_pantilt.f3d')))
vp = app.activeViewport
def shot(name, orient):
    cam = vp.camera; cam.viewOrientation = orient; cam.isFitView = True; vp.camera = cam; vp.refresh()
    vp.saveAsImageFile(os.path.join(OUT, name), 1600, 1100)
shot('gorunum_iso.png', adsk.core.ViewOrientations.IsoTopRightViewOrientation)
shot('gorunum_on.png', adsk.core.ViewOrientations.FrontViewOrientation)
shot('gorunum_sag.png', adsk.core.ViewOrientations.RightViewOrientation)
shot('gorunum_ust.png', adsk.core.ViewOrientations.TopViewOrientation)
set_pose(45, -30); shot('gorunum_hareket.png', adsk.core.ViewOrientations.IsoTopRightViewOrientation); set_pose(0, 0)
doc.name = 'JARVIS pan-tilt'
