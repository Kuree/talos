// RUN: talos -O3 %s -o %t
// RUN: %t --seed=7 | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t --seed=7 | FileCheck %s

// Each singular element of an unpacked array belongs to the set (11.4.13).
module top;
  class C;
    rand int x;
    int a[][2];
    int b[$][$];
    int d[int][2];
    constraint members { x inside {a, b, d}; }
  endclass
  C c = new;
  bit [7:0] seen;
  int bad;
  initial begin
    c.a = new[1];
    c.a[0] = '{1, 2};
    c.b.push_back('{});
    c.b.push_back('{3, 4});
    c.d[9] = '{5, 6};
    repeat (128) begin
      if (!c.randomize() || c.x < 1 || c.x > 6) bad++;
      seen[c.x] = 1;
    end
    c.a.delete();
    c.b.delete();
    c.d.delete();
    c.x = 77;
    if (c.randomize() || c.x != 77) bad++;
    $display("bad=%0d seen=%h", bad, seen);
    // CHECK: bad=0 seen=7e
  end
endmodule
