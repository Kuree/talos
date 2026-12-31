// RUN: %talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: %talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: %talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: %talos -O3 --debug-check-wakeups %s -o %t.wk && %t.wk | FileCheck %s

// IEEE 1800-2023 6.12, 7.6, 7.10.3, 9.4.2, 9.4.2.2, 11.4.5, 13.5.2:
// Whole-container assignments of nested containers that preserve every size,
// key, default and element value do not wake @* even with live inner
// references while still outdating them; direct real element/member NaN writes
// wake @* while whole-struct NaN assignments compare by bytes.

module top;
  typedef int IntQ[$];
  typedef struct {
    int q[$] = '{4, 8};
    int d[] = '{9, 13};
    int t[string] = '{"a": 12, default: 5};
    int v = 3;
  } Row;
  typedef int IntMap[int];
  typedef struct { real r; } RealBox;
  typedef struct { RealBox q[$]; } RealRow;
  typedef real RealQ[$];

  IntQ q2[$];
  Row qr[$];
  Row r;
  IntMap maps[];
  IntQ qref[$];
  RealRow qnan[$];
  RealQ rqnan[$];
  int nanHits = 0;
  int realNanHits = 0;

  task automatic insertval(ref int x);
    x = 7;
  endtask

  task automatic hold(ref int x);
    #2 x = 99;
    $display("ref %0d %0d", x, qref[0][0]);
  endtask

  always @* $display("q2 %0d %0d", $time, q2[0][0]);
  always @* $display("qr %0d %0d", $time, qr[0].q[0]);
  always @* $display("map %0d %0d", $time, maps[0].num());
  always @* begin
    if (qnan.size())
      nanHits++;
  end
  always @* begin
    if (rqnan.size())
      realNanHits++;
  end

  initial begin
    // Nested queue literal: quiet at time 2.
    #1 q2 = '{'{4, 7}};
    #1 q2 = '{'{4, 7}};
    #1 q2 = '{'{5, 7}};

    // Nested struct row with queue, dynarray, assoc default: quiet at time 5.
    #1 r.q = '{4, 8}; qr = '{r};
    #1 qr = '{r};
    #1 r.q[0] = 5; qr = '{r};

    // Dynarray of empty assoc maps: quiet at time 8.
    #1 maps = new[1];
    #1 maps = new[1];
    #1 insertval(maps[0][1]);

    // Equal whole nested assignment with a live inner reference still outdates
    // the reference so the task keeps its own copy.
    #1 qref = '{'{4, 7}};
    fork hold(qref[0][0]); join_none
    #1 qref = '{'{4, 7}};
    #2;

    // A NaN assigned again wakes @*, whether with the whole struct, by itself
    // or as an element of a nested queue (6.12, 9.4.2, 11.4.5).
    begin
      bit [63:0] nanBits = 64'h7ff8_0000_0000_0001;
      RealRow nr;
      nr.q = '{'{$bitstoreal(nanBits)}};
      #1 qnan = '{nr};
      #1 qnan = '{nr};
      #1 qnan[0].q[0].r = $bitstoreal(nanBits);
      #1 rqnan = '{'{$bitstoreal(nanBits)}};
      #1 rqnan = '{'{$bitstoreal(nanBits)}};
      #1 $display("nan %0d %0d", nanHits, realNanHits);
    end
  end
endmodule

// CHECK: q2 1 4
// CHECK-NEXT: q2 3 5
// CHECK-NEXT: qr 4 4
// CHECK-NEXT: qr 6 5
// CHECK-NEXT: map 7 0
// CHECK-NEXT: map 9 1
// CHECK-NEXT: ref 99 4
// CHECK-NEXT: nan 3 2
