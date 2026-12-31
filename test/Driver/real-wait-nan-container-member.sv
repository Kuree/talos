// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.vr && %t.vr | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vf && %t.vf | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s

// IEEE 1800-2023 6.12, 9.4.2: a real changes only when its representation bits
// change, so @(q[0].r) and @(c.s.r) with r holding a NaN must stay suspended
// when a sibling field, another element, or the container size changes, and
// wake when r's NaN payload or value bits actually change.
typedef struct {
  real r;
  int a;
} Sample;

typedef struct {
  shortreal r;
  int a;
} ShortSample;

class Box;
  Sample s;
  ShortSample sf;
endclass

module top;
  Sample q[$];
  Sample da[];
  Sample aa[int];
  Box c = new;
  Box c2 = new;
  real nan1 = $bitstoreal(64'h7ff8_0000_0000_0001);
  real nan2 = $bitstoreal(64'h7ff8_0000_0000_0002);
  shortreal snan1 = $bitstoshortreal(32'h7fc0_0001);
  shortreal snan2 = $bitstoshortreal(32'h7fc0_0002);
  int wq, wda, waa, wc, wcf;

  initial begin
    q = '{'{nan1, 1}, '{2.0, 2}};
    da = new[2];
    da[0] = '{nan1, 1};
    da[1] = '{2.0, 2};
    aa[0] = '{nan1, 1};
    aa[1] = '{2.0, 2};
    c.s = '{nan1, 1};
    c.sf = '{snan1, 1};
    c2.s = '{nan1, 99};
    c2.sf = '{snan1, 99};
    #1;
    fork
      forever begin @(q[0].r); wq++; end
      forever begin @(da[0].r); wda++; end
      forever begin @(aa[0].r); waa++; end
      forever begin @(c.s.r); wc++; end
      forever begin @(c.sf.r); wcf++; end
    join_none
    #1;
    // Sibling field, another element, size change, whole-struct NBA, handle swap.
    q[0].a = 9;
    q[1].r = 3.0;
    q.push_back('{4.0, 4});
    da[0].a = 9;
    da[1].r = 3.0;
    da = new[3](da);
    aa[0].a = 9;
    aa[1].r = 3.0;
    aa[2] = '{4.0, 4};
    c.s.a = 9;
    c.s <= '{nan1, 10};
    c.sf.a = 9;
    #1 c = c2;
    #1 $display("quiet %0d %0d %0d %0d %0d", wq, wda, waa, wc, wcf);
    // Changing NaN payload bits must wake every wait.
    q[0].r = nan2;
    da[0].r = nan2;
    aa[0].r = nan2;
    c.s.r = nan2;
    c.sf.r = snan2;
    #1 $display("changed %0d %0d %0d %0d %0d", wq, wda, waa, wc, wcf);
    $finish(0);
  end

  // CHECK: quiet 0 0 0 0 0
  // CHECK-NEXT: changed 1 1 1 1 1
endmodule
