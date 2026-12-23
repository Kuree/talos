// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A tolerance range in a constraint has bounds of the type of its center, to
// which a real tolerance is truncated, in ascending order whatever the sign of
// the tolerance (IEEE 1800-2023 11.4.13, 18.5.3). The center may be random.
module top;
  class item;
    rand int abs, rel, neg, back, center, around, guarded, called;
    rand bit [7:0] frac;
    rand bit [3:0] wrap, weighted;
    rand int each[3];
    rand real r;
    rand shortreal s;
    int k = 7;
    real t = 1.9, nominal = 3.3;
    function int pick(int v);
      return (v inside {[5 +/- 1]}) ? 3 : 4;
    endfunction
    constraint c {
      abs inside {[5 +/- 1]};
      rel inside {[k +%- 20]};
      neg inside {[-7 +%- 25]};
      back inside {[100 +/- -3]};
      !(back inside {[100 +/- 1]});
      center inside {[-60:-50]};
      around inside {[center +%- 10]};
      frac inside {[k +/- t]};
      wrap inside {[4'd0 +/- 4'd1]};
      foreach (each[i]) each[i] inside {[i*10 +/- i]};
      r inside {[nominal +%- 1.0]};
      s inside {[2.0 +/- 0.5]};
      if (k inside {[8 +/- 1]}) guarded == 1; else guarded == 0;
      called == pick(k - 1) * 10 + pick(k);
    }
  endclass
  class choice;
    rand bit [3:0] v;
    constraint c { v dist {[4'd9 +/- 4'd2] := 1, [4'd2 +%- 50] :/ 1}; }
  endclass

  item i = new;
  choice d = new;
  int seen[string][int], scoped, bad;

  function automatic void check(string name, bit ok);
    if (ok) return;
    bad++;
    $display("%s is out of range: %p", name, i);
  endfunction

  initial begin
    repeat (100) begin
      if (!i.randomize() || !d.randomize()) $display("failed");
      check("abs", i.abs inside {[4:6]});
      check("rel", i.rel inside {[6:8]});
      check("neg", i.neg inside {[-8:-6]});
      check("back", i.back inside {97, 98, 102, 103});
      check("around", i.around inside {[i.center - 6 : i.center + 6]} &&
                      (i.around - i.center) * 10 <= -i.center &&
                      (i.center - i.around) * 10 <= -i.center);
      check("frac", i.frac inside {[6:8]});
      check("wrap", i.wrap != 0);
      check("each", i.each[0] == 0 && i.each[1] inside {[9:11]} &&
                    i.each[2] inside {[18:22]});
      check("r", i.r > 3.2669 && i.r < 3.3331);
      check("s", i.s >= 1.5 && i.s <= 2.5);
      check("dist", d.v inside {[7:11], [1:3]});
      if (!std::randomize(scoped) with { scoped inside {[i.k +/- 2]}; })
        $display("failed");
      check("scoped", scoped inside {[5:9]});
      seen["abs"][i.abs] = 1;
      seen["rel"][i.rel] = 1;
      seen["neg"][i.neg] = 1;
      seen["frac"][i.frac] = 1;
      seen["dist"][d.v] = 1;
    end
    // CHECK: bad 0
    $display("bad %0d", bad);
    // CHECK-NEXT: 3 3 3 3 8
    $display("%0d %0d %0d %0d %0d", seen["abs"].size(), seen["rel"].size(),
             seen["neg"].size(), seen["frac"].size(), seen["dist"].size());
    // CHECK-NEXT: 1 34
    $display("%0d %0d", i.guarded, i.called);
  end
endmodule
