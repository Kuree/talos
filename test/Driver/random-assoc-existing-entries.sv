// RUN: talos --execution-tier=native -O3 %s -o %t
// RUN: %t --seed=43 | FileCheck %s

// The solver updates values at the existing associative keys (IEEE 1800-2023
// 18.4 and 18.5.8, lrm-2023.txt:34423–34426,35141–35157).
module top;
  class C;
    rand int entries[int];
    constraint values { foreach (entries[i]) entries[i] == 100 + i; }
    constraint impossible { foreach (entries[j]) if (j == 42) entries[j] == 0; }
  endclass
  class TextKeys;
    rand int entries[string];
    constraint values { foreach (entries[key]) entries[key] == key.len(); }
  endclass
  class Ranges;
    rand int entries[int];
    constraint values {
      foreach (entries[i]) entries[i] inside {[1000 + 100*i : 1003 + 100*i]};
    }
  endclass
  C fixture = new;
  TextKeys strings = new;
  Ranges ranges = new;
  bit result;
  initial begin
    result = fixture.randomize();
    $display("empty=%0d entries=%0d", result, fixture.entries.num());
    fixture.entries[5] = 50;
    fixture.entries[42] = 420;
    fixture.entries[-7] = 70;
    fixture.entries[1] = 10;
    result = fixture.randomize();
    $display("failed=%0b retained=%0d,%0d,%0d,%0d keys=%0d absent=%0d", result,
             fixture.entries[-7], fixture.entries[1], fixture.entries[5],
             fixture.entries[42], fixture.entries.num(),
             fixture.entries.exists(2));
    fixture.impossible.constraint_mode(0);
    result = fixture.randomize();
    $display("solved=%0b entries=%0d values=%0d,%0d,%0d,%0d absent=%0d", result,
             fixture.entries.num(), fixture.entries[-7], fixture.entries[1],
             fixture.entries[5], fixture.entries[42], fixture.entries.exists(2));

    fixture.entries.rand_mode(0);
    result = fixture.randomize();
    $display("frozen=%0b values=%0d,%0d,%0d,%0d keys=%0d absent=%0d", result,
             fixture.entries[-7], fixture.entries[1], fixture.entries[5],
             fixture.entries[42], fixture.entries.num(),
             fixture.entries.exists(2));
    fixture.entries[5] = 777;
    result = fixture.randomize();
    $display("frozen-conflict=%0b values=%0d,%0d,%0d,%0d keys=%0d absent=%0d",
             result, fixture.entries[-7], fixture.entries[1], fixture.entries[5],
             fixture.entries[42], fixture.entries.num(),
             fixture.entries.exists(2));

    strings.entries["b"] = 9;
    strings.entries["a"] = 9;
    strings.entries["zz"] = 9;
    result = strings.randomize();
    $display("strings=%0b values=%0d,%0d,%0d keys=%0d", result,
             strings.entries["b"], strings.entries["a"], strings.entries["zz"],
             strings.entries.num());

    ranges.entries[-7] = 0;
    ranges.entries[1] = 0;
    ranges.entries[5] = 0;
    ranges.entries[42] = 0;
    ranges.srandom(17);
    if (!ranges.randomize()) $fatal(1, "entry range solve failed");
    foreach (ranges.entries[i])
      if (!(ranges.entries[i] inside {[1000 + 100*i : 1003 + 100*i]}))
        $fatal(1, "value outside the range for key %0d", i);
    $display("ranges=%0d,%0d,%0d,%0d keys=%0d absent=%0d",
             ranges.entries[-7], ranges.entries[1], ranges.entries[5],
             ranges.entries[42], ranges.entries.num(), ranges.entries.exists(2));
    $finish;
  end
endmodule

// CHECK: empty=1 entries=0
// CHECK-NEXT: failed=0 retained=70,10,50,420 keys=4 absent=0
// CHECK-NEXT: solved=1 entries=4 values=93,101,105,142 absent=0
// CHECK-NEXT: frozen=1 values=93,101,105,142 keys=4 absent=0
// CHECK-NEXT: frozen-conflict=0 values=93,101,777,142 keys=4 absent=0
// CHECK-NEXT: strings=1 values=1,1,2 keys=3
// CHECK-NEXT: ranges=303,1102,1503,5200 keys=4 absent=0
