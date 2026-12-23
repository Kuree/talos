// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A class may have a distribution beside a random real, which a constraint may
// also relate to the distributed value (IEEE 1800-2023 18.4, 18.5.3).
module top;
  class C;
    rand real r;
    rand shortreal f;
    rand bit [3:0] k;
    rand int x;
    constraint c {
      r >= 1.5; r < 2.5;
      f inside {[-1.0:1.0]};
      k dist {2 := 1, 5 := 3, [8:9] :/ 4};
      x dist {[$:5] := 1, 7 := 2};
    }
  endclass
  class D;
    rand real r;
    rand bit [3:0] k;
    constraint c {
      r inside {[0.0:1.0]};
      k dist {1 := 1, 3 := 1};
      k == 3 -> r > 0.5;
    }
  endclass
  // More than 64 random bits.
  class W;
    rand real r;
    rand bit [79:0] w;
    rand bit [3:0] k;
    constraint c {
      r > 0.0; r < 1.0;
      w[79:76] == 5;
      k dist {1 := 1, 3 := 3};
    }
  endclass
  function automatic bit near(int count, int expected);
    return count > expected * 6 / 10 && count < expected * 14 / 10;
  endfunction
  initial begin
    automatic C c = new;
    automatic D d = new;
    automatic W w = new;
    int h[16], dh[16], wh[16], bad;
    repeat (800) begin
      if (!c.randomize()) bad++;
      h[c.k]++;
      if (!(c.r >= 1.5 && c.r < 2.5 && c.f >= -1.0 && c.f <= 1.0)) bad++;
      if (!(c.x <= 5 || c.x == 7)) bad++;
    end
    repeat (400) begin
      if (!d.randomize()) bad++;
      dh[d.k]++;
      if (!(d.r >= 0.0 && d.r <= 1.0) || (d.k == 3 && d.r <= 0.5)) bad++;
    end
    repeat (400) begin
      if (!w.randomize()) bad++;
      wh[w.k]++;
      if (!(w.r > 0.0 && w.r < 1.0) || w.w[79:76] != 5) bad++;
    end
    $display("bad %0d", bad);
    $display("c %b", near(h[2], 100) && near(h[5], 300) && near(h[8], 200) &&
                     near(h[9], 200));
    $display("d %b", near(dh[1], 200) && near(dh[3], 200));
    $display("w %b", near(wh[1], 100) && near(wh[3], 300));
  end
endmodule

// CHECK: bad 0
// CHECK-NEXT: c 1
// CHECK-NEXT: d 1
// CHECK-NEXT: w 1
