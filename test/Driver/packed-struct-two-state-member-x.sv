// RUN: %talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s --check-prefix=FOUR
// RUN: %talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s --check-prefix=FOUR
// RUN: %talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck %s --check-prefix=TWO
// RUN: %talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s --check-prefix=FOUR
// RUN: %talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s --check-prefix=FOUR
// RUN: %talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s --check-prefix=FOUR
// RUN: %talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s --check-prefix=FOUR

// IEEE 1800-2023 7.2.1, 7.3.1: a packed structure or union containing any
// four-state member is stored as a four-state vector; two-state members
// convert 4-state to 2-state only when read as that member, and 2-state to
// 4-state when written as that member.
// FOUR: wide=x1x x1x nested=1xx read=00 self=x10 rebuilt=x10 pu=x1x 010
// TWO: wide=010 010 nested=100 read=00 self=010 rebuilt=010 pu=010 010

module tb;
  typedef struct packed { logic [127:0] a; logic b; bit c; } wide_s_t;
  typedef struct packed { bit x; bit y; } inner_2s_t;
  typedef struct packed { logic [127:0] pad; logic a; inner_2s_t sub; } nested_s_t;
  typedef union packed { logic [2:0] a; bit [2:0] b; } pu_t;

  logic [129:0] r;
  logic [130:0] rn;
  logic [2:0] ru = 3'bx1x;
  logic i = 1'b1;
  logic [259:0] w;
  logic [130:0] wn;
  bit [1:0] rsub;
  logic [129:0] wself, wrebuilt;
  logic [2:0] wpu;
  bit [2:0] bpu;

  always_comb begin
    automatic wide_s_t t = r;
    automatic wide_s_t t2 = r;
    automatic wide_s_t t3 = r;
    automatic nested_s_t tn = rn;
    automatic pu_t u = ru;
    t.b = i;
    w = {2{t}};

    tn.a = i;
    wn = tn;
    rsub = tn.sub;

    t2.b = i;
    t2.c = t2.c;
    wself = t2;

    t3.b = i;
    wrebuilt = wide_s_t'{t3.a, t3.b, t3.c};

    wpu = u;
    bpu = u.b;

    for (int k = 0; k < 3; k++) begin end
  end

  initial begin
    #1;
    $display("wide=%b %b nested=%b read=%b self=%b rebuilt=%b pu=%b %b",
             w[2:0], w[132:130], wn[2:0], rsub, wself[2:0], wrebuilt[2:0],
             wpu, bpu);
    $finish(0);
  end
endmodule
