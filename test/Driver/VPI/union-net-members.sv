// RUN: %split-file %s %t
// RUN: %target_clang %target_pic -c %t/probe.c -I%resource_dir/include -o %t.o
// RUN: talos -O0 --vpi=read %t/top.sv %t.o -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 --vpi=read %t/top.sv %t.o -o %t.read && %t.read | FileCheck %s
// RUN: talos -O3 --vpi=full %t/top.sv %t.o -o %t.full && %t.full | FileCheck %s
// RUN: talos -O3 --vpi=full --two-state %t/top.sv %t.o -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --vpi=full --native-scheduler=generic %t/top.sv %t.o -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --vpi=full --execution-tier=bytecode %t/top.sv %t.o -o %t.bc && %t.bc | FileCheck %s

// VPI finds members of unpacked and packed union nets by name and by
// vpiMember iteration across scalar, wide, nested, and packed-array union
// nets (IEEE 1800-2023 37.16, 37.26).

// CHECK:      u2 type=vpiUnionNet packed=0 count=2
// CHECK-NEXT:   by_name top.u2.a val=10 parent=top.u2 sum=1
// CHECK-NEXT:   member top.u2.a val=10 parent=top.u2 sum=1
// CHECK-NEXT:   member top.u2.b val=10 parent=top.u2 sum=1
// CHECK-NEXT: uw type=vpiUnionNet packed=0 count=2
// CHECK-NEXT:   by_name top.uw.w72 val=123456789abcdef012 parent=top.uw sum=1
// CHECK-NEXT:   by_name top.uw.w136 val=a500000000000000123456789abcdef012 parent=top.uw sum=1
// CHECK-NEXT: unest type=vpiUnionNet packed=0 count=2
// CHECK-NEXT:   by_name top.unest.s.hi val=ab parent=top.unest.s sum=1
// CHECK-NEXT:   by_name top.unest.s.lo val=cd parent=top.unest.s sum=1
// CHECK-NEXT:   by_name top.unest.arr[0] val=ab parent=top.unest.arr sum=0
// CHECK-NEXT:   by_name top.unest.arr[1] val=cd parent=top.unest.arr sum=0
// CHECK-NEXT: pu type=vpiUnionNet packed=1 count=2
// CHECK-NEXT:   by_name top.pu.w val=cafe parent=top.pu sum=1
// CHECK-NEXT:   member top.pu.w val=cafe parent=top.pu sum=1
// CHECK-NEXT:   member top.pu.b val=cafe parent=top.pu sum=1
// CHECK-NEXT:   by_name top.pu.b.hi val=ca parent=top.pu.b sum=1
// CHECK-NEXT:   by_name top.pu.b.lo val=fe parent=top.pu.b sum=1
// CHECK-NEXT: p2 type=vpiUnionNet packed=1 count=2
// CHECK-NEXT:   by_name top.p2.v val=3c parent=top.p2 sum=1
// CHECK-NEXT: pa type=vpiPackedArrayNet elems=2
// CHECK-NEXT:   elem top.pa[1] type=vpiUnionNet pam=1 idx=1 w=beef
// CHECK-NEXT:   elem top.pa[0] type=vpiUnionNet pam=1 idx=0 w=dead
// CHECK-NEXT: round2 u2.a=01 pu.w=1234

//--- top.sv
module top;
  typedef union {
    logic [1:0] a;
    logic [1:0] b;
  } u2_t;

  typedef union {
    logic [71:0] w72;
    logic [135:0] w136;
  } uwide_t;

  typedef struct {
    logic [7:0] hi;
    logic [7:0] lo;
  } pair_t;

  typedef union {
    pair_t s;
    logic [7:0] arr[2];
  } unest_t;

  typedef union packed {
    logic [15:0] w;
    struct packed {
      logic [7:0] hi;
      logic [7:0] lo;
    } b;
  } punion_t;

  typedef union packed {
    bit [7:0] v;
    bit [1:0][3:0] nib;
  } punion2_t;
  nettype punion2_t nt2_t;

  wire u2_t u2;
  wire uwide_t uw;
  wire unest_t unest;
  wire punion_t pu;
  nt2_t p2;
  wire punion_t [1:0] pa;

  logic [1:0] d2 = 2'b10;
  logic [15:0] dp = 16'hcafe;

  assign u2.a = d2;
  assign uw.w136 = 136'ha5_0000_0000_0000_00_1234_5678_9abc_def0_12;
  assign unest.s.hi = 8'hab;
  assign unest.s.lo = 8'hcd;
  assign pu.w = dp;
  assign p2 = punion2_t'(8'h3c);
  assign pa[1].w = 16'hbeef;
  assign pa[0].w = 16'hdead;

  import "DPI-C" context function void probe_all();
  import "DPI-C" context function void probe_round2();

  initial begin
    #1 probe_all();
    d2 = 2'b01;
    dp = 16'h1234;
    #1 probe_round2();
  end
endmodule

//--- probe.c
#include "sv_vpi_user.h"
#include <stdio.h>

static void check_err(void) {
  s_vpi_error_info e;
  if (vpi_chk_error(&e))
    vpi_printf("VPI_ERR %s\n", e.message);
}

static void show_handle(const char *tag, vpiHandle h, PLI_INT32 fmt) {
  if (!h) {
    vpi_printf("  %s MISSING\n", tag);
    check_err();
    return;
  }
  s_vpi_value v;
  v.format = fmt;
  vpi_get_value(h, &v);
  check_err();
  char vbuf[128];
  snprintf(vbuf, sizeof(vbuf), "%s", v.value.str ? v.value.str : "?");
  vpiHandle p = vpi_handle(vpiParent, h);
  check_err();
  PLI_INT32 sum = vpi_get(vpiStructUnionMember, h);
  check_err();
  char fbuf[128];
  const char *fname = vpi_get_str(vpiFullName, h);
  snprintf(fbuf, sizeof(fbuf), "%s", fname ? fname : "?");
  const char *pname = p ? vpi_get_str(vpiFullName, p) : "NULL";
  vpi_printf("  %s %s val=%s parent=%s sum=%d\n", tag, fbuf, vbuf,
             pname ? pname : "?", (int)sum);
}

static int count_members(vpiHandle root) {
  vpiHandle it = vpi_iterate(vpiMember, root);
  check_err();
  int n = 0;
  if (it) {
    vpiHandle m;
    while ((m = vpi_scan(it)))
      ++n;
    check_err();
  }
  return n;
}

void probe_all(void) {
  vpiHandle u2 = vpi_handle_by_name("top.u2", 0);
  vpi_printf("u2 type=%s packed=%d count=%d\n", vpi_get_str(vpiType, u2),
             (int)vpi_get(vpiPacked, u2), count_members(u2));
  show_handle("by_name", vpi_handle_by_name("top.u2.a", 0), vpiBinStrVal);
  vpiHandle it = vpi_iterate(vpiMember, u2);
  vpiHandle m;
  while (it && (m = vpi_scan(it)))
    show_handle("member", m, vpiBinStrVal);

  vpiHandle uw = vpi_handle_by_name("top.uw", 0);
  vpi_printf("uw type=%s packed=%d count=%d\n", vpi_get_str(vpiType, uw),
             (int)vpi_get(vpiPacked, uw), count_members(uw));
  show_handle("by_name", vpi_handle_by_name("top.uw.w72", 0), vpiHexStrVal);
  show_handle("by_name", vpi_handle_by_name("top.uw.w136", 0), vpiHexStrVal);

  vpiHandle unest = vpi_handle_by_name("top.unest", 0);
  vpi_printf("unest type=%s packed=%d count=%d\n", vpi_get_str(vpiType, unest),
             (int)vpi_get(vpiPacked, unest), count_members(unest));
  show_handle("by_name", vpi_handle_by_name("top.unest.s.hi", 0), vpiHexStrVal);
  show_handle("by_name", vpi_handle_by_name("top.unest.s.lo", 0), vpiHexStrVal);
  show_handle("by_name", vpi_handle_by_name("top.unest.arr[0]", 0),
              vpiHexStrVal);
  show_handle("by_name", vpi_handle_by_name("top.unest.arr[1]", 0),
              vpiHexStrVal);

  vpiHandle pu = vpi_handle_by_name("top.pu", 0);
  vpi_printf("pu type=%s packed=%d count=%d\n", vpi_get_str(vpiType, pu),
             (int)vpi_get(vpiPacked, pu), count_members(pu));
  show_handle("by_name", vpi_handle_by_name("top.pu.w", 0), vpiHexStrVal);
  it = vpi_iterate(vpiMember, pu);
  while (it && (m = vpi_scan(it)))
    show_handle("member", m, vpiHexStrVal);
  show_handle("by_name", vpi_handle_by_name("top.pu.b.hi", 0), vpiHexStrVal);
  show_handle("by_name", vpi_handle_by_name("top.pu.b.lo", 0), vpiHexStrVal);

  vpiHandle p2 = vpi_handle_by_name("top.p2", 0);
  vpi_printf("p2 type=%s packed=%d count=%d\n", vpi_get_str(vpiType, p2),
             (int)vpi_get(vpiPacked, p2), count_members(p2));
  show_handle("by_name", vpi_handle_by_name("top.p2.v", 0), vpiHexStrVal);

  vpiHandle pa = vpi_handle_by_name("top.pa", 0);
  it = vpi_iterate(vpiElement, pa);
  check_err();
  int elems = 0;
  vpiHandle saved[4] = {0};
  while (it && (m = vpi_scan(it)))
    if (elems < 4)
      saved[elems++] = m;
  vpi_printf("pa type=%s elems=%d\n", vpi_get_str(vpiType, pa), elems);
  for (int i = 0; i < elems; ++i) {
    vpiHandle e = saved[i];
    PLI_INT32 pam = vpi_get(vpiPackedArrayMember, e);
    vpiHandle idx = vpi_handle(vpiIndex, e);
    s_vpi_value iv;
    iv.format = vpiIntVal;
    if (idx)
      vpi_get_value(idx, &iv);
    vpiHandle w = vpi_handle_by_name("w", e);
    s_vpi_value wv;
    wv.format = vpiHexStrVal;
    if (w)
      vpi_get_value(w, &wv);
    char ebuf[128], tbuf[64], wbuf[64];
    const char *en = vpi_get_str(vpiFullName, e);
    snprintf(ebuf, sizeof(ebuf), "%s", en ? en : "?");
    const char *tn = vpi_get_str(vpiType, e);
    snprintf(tbuf, sizeof(tbuf), "%s", tn ? tn : "?");
    snprintf(wbuf, sizeof(wbuf), "%s",
             (w && wv.value.str) ? wv.value.str : "MISSING");
    vpi_printf("  elem %s type=%s pam=%d idx=%d w=%s\n", ebuf, tbuf, (int)pam,
               idx ? (int)iv.value.integer : -1, wbuf);
    check_err();
  }
}

void probe_round2(void) {
  vpiHandle a = vpi_handle_by_name("top.u2.a", 0);
  vpiHandle w = vpi_handle_by_name("top.pu.w", 0);
  s_vpi_value va, vw;
  va.format = vpiBinStrVal;
  vw.format = vpiHexStrVal;
  char abuf[32], wbuf[32];
  if (a)
    vpi_get_value(a, &va);
  snprintf(abuf, sizeof(abuf), "%s",
           (a && va.value.str) ? va.value.str : "MISSING");
  if (w)
    vpi_get_value(w, &vw);
  snprintf(wbuf, sizeof(wbuf), "%s",
           (w && vw.value.str) ? vw.value.str : "MISSING");
  vpi_printf("round2 u2.a=%s pu.w=%s\n", abuf, wbuf);
}
