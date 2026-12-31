// REQUIRES: z3
// RUN: talos -O3 %s -o %t.o3 2>&1 | FileCheck %s --check-prefix=WARN --implicit-check-not='statically unsatisfiable'
// RUN: %t.o3 | FileCheck %s --check-prefix=OUT
// RUN: talos -O0 %s -o %t.o0 2>&1 | FileCheck %s --check-prefix=WARN --implicit-check-not='statically unsatisfiable'
// RUN: %t.o0 | FileCheck %s --check-prefix=OUT
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc 2>&1 | FileCheck %s --check-prefix=WARN --implicit-check-not='statically unsatisfiable'
// RUN: %t.bc | FileCheck %s --check-prefix=OUT

// IEEE 1800-2023 18.8, 18.9: emit the compile-time unsatisfiability warning
// only when the hard constraints contradict for every possible state of
// constraint_mode and rand_mode (and reachable dispatch alternatives) at that
// call, while keeping the warning for plain contradictions.

typedef enum bit [2:0] { E_A = 3'd1, E_B = 3'd2 } my_e;
typedef enum bit [64:0] { W65_A = 65'd1, W65_B = 65'd2 } wide65_e;
typedef enum bit [129:0] { W130_A = 130'd1, W130_B = 130'd2 } wide130_e;

class Controlled;
  rand int x;
  constraint c1 { x == 1; }
  constraint c2 { x == 2; }
endclass

// Same constraint block names (c1, c2) in an unrelated class must still warn.
class PlainSameNames;
  rand int x;
  constraint c1 { x == 1; }
  constraint c2 { x == 2; }
endclass

class ClassWideOff;
  rand int x;
  constraint bad { x == 1 && x == 2; }
endclass

class StaticBlockOff;
  rand int x;
  static constraint sc1 { x == 1; }
  constraint c2 { x == 2; }
endclass

class PreRandOff;
  rand int x;
  constraint p1 { x == 1; }
  constraint p2 { x == 2; }
  function void pre_randomize();
    p1.constraint_mode(0);
  endfunction
endclass

class BaseCtrl;
  rand int x;
  constraint bc1 { x == 1; }
endclass

class DerCtrl extends BaseCtrl;
  constraint dc2 { x == 2; }
endclass

class InlineOff;
  rand int x;
  constraint ic1 { x == 1; }
endclass

class EnumRandOff;
  rand my_e e;
  constraint ce { e == 3'd5; }
endclass

class EnumRandCOff;
  randc my_e e;
  rand int y;
  constraint ce { e == 3'd5; y == 7; }
endclass

class EnumChecker;
  rand my_e e;
  constraint ce { e == 3'd5; }
endclass

class EnumExplicit;
  rand my_e e;
  rand int y;
  constraint ce { e == 3'd5; y == 9; }
endclass

class EnumArrayOff;
  rand my_e arr[2];
  constraint ca { arr[0] == 3'd5; }
endclass

class WideEnumOff;
  rand wide65_e w65;
  rand wide130_e w130;
  constraint cw { w65 == 65'd7; w130 == 130'd9; }
endclass

class ChildBad;
  rand int y;
  constraint bad { y == 1 && y == 2; }
endclass

class ParentHandleOff;
  rand ChildBad ch;
  function new(); ch = new(); endfunction
endclass

class ParentAllOff;
  rand ChildBad ch;
  function new(); ch = new(); endfunction
endclass

class ParentNullable;
  rand ChildBad ch;
endclass

class BasePolyOk;
  rand int x;
  constraint c1 { x == 1; }
  constraint c2 { x == 2; }
endclass

class DerPolyOk extends BasePolyOk;
  constraint c1 { x == 2; }
endclass

class DynEmpty;
  rand int q[];
  constraint cq { foreach (q[i]) q[i] == 1; foreach (q[i]) q[i] == 2; }
endclass

class UnrelatedDisabled;
  rand int x, y;
  constraint u { y > 0; }
  constraint a { x == 1; }
  constraint b { x == 2; }
endclass

class InlineBad;
  rand int x;
  constraint c1 { x > 0; }
endclass

class PlainIntRandOff;
  rand int x;
  constraint a { x == 1; }
  constraint b { x == 2; }
endclass

class PlainEnum;
  rand my_e e;
  constraint c { e == 3'd5; }
endclass

class EnumStillBad;
  rand my_e e;
  constraint c { e == 3'd1 && e == 3'd2; }
endclass

class QueryOnly;
  rand int x;
  constraint a { x == 1; }
  constraint b { x == 2; }
endclass

class EnumQueryOnly;
  rand my_e e;
  constraint c { e == 3'd5; }
endclass

class BaseAllBad;
  rand int x;
  constraint bad { x == 1 && x == 2; }
endclass

class DerAllBad extends BaseAllBad;
  rand int y;
endclass

class ChildOk;
  rand int y;
endclass

class ParentOwnBad;
  rand int px;
  rand ChildOk ch;
  constraint pbad { px == 1 && px == 2; }
endclass

class CheckerStillBad;
  rand int x;
  constraint bad { x == 1 && x == 2; }
endclass

module top;
  initial begin
    automatic Controlled ctrl = new();
    automatic ClassWideOff cwo = new();
    automatic StaticBlockOff sbo = new();
    automatic PreRandOff pro = new();
    automatic DerCtrl dc = new();
    automatic BaseCtrl bc = dc;
    automatic InlineOff io = new();
    automatic EnumRandOff ero = new();
    automatic EnumRandCOff erco = new();
    automatic EnumChecker ec = new();
    automatic EnumExplicit ee = new();
    automatic EnumArrayOff eao = new();
    automatic WideEnumOff weo = new();
    automatic ParentHandleOff pho = new();
    automatic ParentAllOff pao = new();
    automatic ParentNullable pn = new();
    automatic DerPolyOk dpo = new();
    automatic BasePolyOk bpo = dpo;
    automatic DynEmpty de = new();

    automatic PlainSameNames psn = new();
    automatic UnrelatedDisabled ud = new();
    automatic InlineBad ib = new();
    automatic PlainIntRandOff piro = new();
    automatic PlainEnum pe = new();
    automatic EnumStillBad esb = new();
    automatic QueryOnly qo = new();
    automatic EnumQueryOnly eqo = new();
    automatic DerAllBad dab = new();
    automatic BaseAllBad bab = dab;
    automatic ParentOwnBad pob = new();
    automatic CheckerStillBad csb = new();
    int ok, qm, qr;

    // Cases that can succeed under constraint_mode / rand_mode / dispatch:
    // none of these may emit a statically unsatisfiable warning.
    ctrl.c1.constraint_mode(0);
    ok = ctrl.randomize();
    $display("ctrl=%0d x=%0d", ok, ctrl.x);

    cwo.constraint_mode(0);
    ok = cwo.randomize();
    $display("cwo=%0d", ok);

    sbo.sc1.constraint_mode(0);
    ok = sbo.randomize();
    $display("sbo=%0d x=%0d", ok, sbo.x);

    ok = pro.randomize();
    $display("pro=%0d x=%0d", ok, pro.x);

    bc.constraint_mode(0);
    ok = dc.randomize();
    $display("dc=%0d", ok);

    io.ic1.constraint_mode(0);
    ok = io.randomize() with { x == 2; };
    $display("io=%0d x=%0d", ok, io.x);

    ero.e = my_e'(3'd5);
    ero.e.rand_mode(0);
    ok = ero.randomize();
    $display("ero=%0d e=%0d", ok, ero.e);

    erco.e = my_e'(3'd5);
    erco.e.rand_mode(0);
    ok = erco.randomize();
    $display("erco=%0d e=%0d y=%0d", ok, erco.e, erco.y);

    ec.e = my_e'(3'd5);
    ok = ec.randomize(null);
    $display("ec=%0d e=%0d", ok, ec.e);

    ee.e = my_e'(3'd5);
    ok = ee.randomize(y);
    $display("ee=%0d e=%0d y=%0d", ok, ee.e, ee.y);

    eao.arr[0] = my_e'(3'd5);
    eao.arr[0].rand_mode(0);
    ok = eao.randomize();
    $display("eao=%0d a0=%0d", ok, eao.arr[0]);

    weo.w65 = wide65_e'(65'd7);
    weo.w130 = wide130_e'(130'd9);
    weo.w65.rand_mode(0);
    weo.w130.rand_mode(0);
    ok = weo.randomize();
    $display("weo=%0d", ok);

    pho.ch.rand_mode(0);
    ok = pho.randomize();
    $display("pho=%0d", ok);

    pao.rand_mode(0);
    ok = pao.randomize();
    $display("pao=%0d", ok);

    pn.ch = null;
    ok = pn.randomize();
    $display("pn=%0d", ok);

    ok = bpo.randomize();
    $display("bpo=%0d x=%0d", ok, bpo.x);

    ok = de.randomize();
    $display("de=%0d sz=%0d", ok, de.q.size());

    // Unconditionally unsatisfiable cases: every one of these must warn once.
    // WARN: [[@LINE+1]]:{{[0-9]+}}): warning: randomize hard constraints are statically unsatisfiable
    ok = psn.randomize();
    $display("psn=%0d", ok);

    ud.u.constraint_mode(0);
    // WARN: [[@LINE+1]]:{{[0-9]+}}): warning: randomize hard constraints are statically unsatisfiable
    ok = ud.randomize();
    $display("ud=%0d", ok);

    ib.constraint_mode(0);
    // WARN: [[@LINE+1]]:{{[0-9]+}}): warning: randomize hard constraints are statically unsatisfiable
    ok = ib.randomize() with { x == 1 && x == 2; };
    $display("ib=%0d", ok);

    piro.x.rand_mode(0);
    // WARN: [[@LINE+1]]:{{[0-9]+}}): warning: randomize hard constraints are statically unsatisfiable
    ok = piro.randomize();
    $display("piro=%0d", ok);

    // WARN: [[@LINE+1]]:{{[0-9]+}}): warning: randomize hard constraints are statically unsatisfiable
    ok = pe.randomize();
    $display("pe=%0d", ok);

    esb.e.rand_mode(0);
    // WARN: [[@LINE+1]]:{{[0-9]+}}): warning: randomize hard constraints are statically unsatisfiable
    ok = esb.randomize();
    $display("esb=%0d", ok);

    qm = qo.a.constraint_mode();
    // WARN: [[@LINE+1]]:{{[0-9]+}}): warning: randomize hard constraints are statically unsatisfiable
    ok = qo.randomize();
    $display("qo=%0d qm=%0d", ok, qm);

    qr = eqo.e.rand_mode();
    // WARN: [[@LINE+1]]:{{[0-9]+}}): warning: randomize hard constraints are statically unsatisfiable
    ok = eqo.randomize();
    $display("eqo=%0d qr=%0d", ok, qr);

    // WARN: [[@LINE+1]]:{{[0-9]+}}): warning: randomize hard constraints are statically unsatisfiable
    ok = bab.randomize();
    $display("bab=%0d", ok);

    // WARN: [[@LINE+1]]:{{[0-9]+}}): warning: randomize hard constraints are statically unsatisfiable
    ok = pob.randomize();
    $display("pob=%0d", ok);

    // WARN: [[@LINE+1]]:{{[0-9]+}}): warning: randomize hard constraints are statically unsatisfiable
    ok = csb.randomize(null);
    $display("csb=%0d", ok);
  end
endmodule

// OUT: ctrl=1 x=2
// OUT: cwo=1
// OUT: sbo=1 x=2
// OUT: pro=1 x=2
// OUT: dc=1
// OUT: io=1 x=2
// OUT: ero=1 e=5
// OUT: erco=1 e=5 y=7
// OUT: ec=1 e=5
// OUT: ee=1 e=5 y=9
// OUT: eao=1 a0=5
// OUT: weo=1
// OUT: pho=1
// OUT: pao=1
// OUT: pn=1
// OUT: bpo=1 x=2
// OUT: de=1 sz=0
// OUT: psn=0
// OUT: ud=0
// OUT: ib=0
// OUT: piro=0
// OUT: pe=0
// OUT: esb=0
// OUT: qo=0 qm=1
// OUT: eqo=0 qr=1
// OUT: bab=0
// OUT: pob=0
// OUT: csb=0
