// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// randomize() written directly in a branch of a fork solves its constraints
// as it does elsewhere: it succeeds whenever they have a solution
// (IEEE 1800-2023 9.3.2, 18.6.1, 18.6.3).
class Item;
  rand bit [15:0] y;
  int bounds[$] = '{3, 65530};
  constraint above { foreach (bounds[i]) y > bounds[i]; }
endclass

module automatic top;
  Item item = new;
  int queue[$] = '{70000, 123456789};
  int product = 16;

  initial begin
    fork
      begin
        int v, failed, wrong;
        repeat (100)
          if (!std::randomize(v) with { v dist {1 := 1, 2 := 3}; }) failed++;
          else if (!(v inside {1, 2})) wrong++;
        // CHECK: dist failed 0 wrong 0
        $display("dist failed %0d wrong %0d", failed, wrong);
      end
    join
    fork
      begin
        bit [3:0] v, w;
        int failed, wrong;
        repeat (100)
          if (!std::randomize(v, w) with { v * w == product; v < w; }) failed++;
          else if (v * w != 16 || v >= w) wrong++;
        // CHECK-NEXT: product failed 0 wrong 0
        $display("product failed %0d wrong %0d", failed, wrong);
      end
    join
    fork
      begin
        int v, failed, wrong;
        repeat (100)
          if (!std::randomize(v) with { v inside {queue}; }) failed++;
          else if (v != 70000 && v != 123456789) wrong++;
        // CHECK-NEXT: inside failed 0 wrong 0
        $display("inside failed %0d wrong %0d", failed, wrong);
      end
    join
    fork
      begin
        int failed, wrong;
        repeat (100)
          if (!item.randomize()) failed++;
          else if (item.y <= 65530) wrong++;
        // CHECK-NEXT: foreach failed 0 wrong 0
        $display("foreach failed %0d wrong %0d", failed, wrong);
      end
    join_none
    wait fork;
    // CHECK-NEXT: done
    $display("done");
  end
endmodule
