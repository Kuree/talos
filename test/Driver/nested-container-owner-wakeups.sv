// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 7.8.6, 7.10.3, 9.2.2.2.1, 9.4.2, 9.4.2.2, 13.5.2:
// direct in-place mutations to nested containers keep live sibling references
// attached and wake @* and always_comb once per real change without waking on
// unchanged writes or invalid associative keys. @* does not wait for the
// properties of an object, so the write at time 3 wakes nothing.
// CHECK: W1
// CHECK-NEXT: W4
// CHECK-NEXT: W5
// CHECK-NEXT: W7
// CHECK-NEXT: comb=1:7,4:7,5:9,
// CHECK-NEXT: live=18 18

class Box;
  struct {
    int tag;
    int rows[$][$];
  } s;
endclass

typedef struct {
  int a[$];
  int q[$];
} Pair;

module top;
  Box b = new;
  int q[$][$];
  int m[logic [3:0]][$];
  Pair pairs[int];
  int z;
  int ref_seen;
  string comb_log = "";

  task automatic hold_ref(ref int r);
    #2 r = 18;
    ref_seen = r;
  endtask

  always_comb
    if ($time && q.size() > 0 && q[0].size() > 1)
      comb_log = {comb_log, $sformatf("%0d:%0d,", $time, q[0][1])};

  initial #0 forever @* begin
    $display("W%0d", $time);
    z = b.s.tag + q.size() + m.num();
  end

  initial begin
    q = '{'{1, 2, 3}};
    b.s.rows = '{'{10, 20, 30}};
    m = '{default: '{1, 2}};
    m[4'd1] = '{5, 6};
    pairs[0].a = '{7};
    fork
      hold_ref(pairs[0].a[0]);
      begin
        #1 pairs[0].q = '{1};
      end
    join_none

    #1 q[0][1] = 7;
    #1 q[0][1] = 7;
    #1 b.s.rows[0][0]++;
    #1 q[0].push_back(9);
    #1 q[0][0:1] = '{8, 9};
    #1 q[0][0:1] = '{8, 9};
    #1 m[4'd1][0:1] = '{7, 8};
    #1 if ($isunknown(4'bx)) m[4'bx][0:1] = '{3, 4};
    #1 begin
      $display("comb=%s", comb_log);
      $display("live=%0d %0d", ref_seen, pairs[0].a[0]);
      $finish(0);
    end
  end
endmodule
