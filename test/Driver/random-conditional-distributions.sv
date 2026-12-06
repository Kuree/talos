// REQUIRES: compiled-sampler
// RUN: talos --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A distribution can be selected by a random predicate and can use an
// integral weight expression (lrm-2023.txt:34794–34809,35075–35082).
module top;
  class Branch;
    rand bit choose;
    rand bit [3:0] value;
    constraint choices {
      if (choose) value dist {0 := 1, 15 := 9};
      else value dist {0 := 9, 15 := 1};
    }
  endclass

  class OrderedBranch;
    rand bit choose;
    rand bit [3:0] value;
    constraint choices {
      solve choose before value;
      if (choose) value dist {0 := 1, 15 := 9};
      else value dist {0 := 9, 15 := 1};
    }
  endclass

  class Weight;
    rand bit weight;
    rand bit [3:0] value;
    constraint choices { value dist {0 := 1, 4 := (weight ? 9 : 0)}; }
  endclass

  class UnequalSupport;
    rand bit choose;
    rand bit [3:0] value;
    // Use the legal combinations for the unweighted selector's marginal
    // (18.5.9, lrm-2023.txt:35306–35310). The run samples 9 legal
    // assignments with choose=0 and 2 with choose=1, then applies weights.
    constraint choices {
      if (choose) value dist {0 := 1, 15 := 9};
      else value dist {[0:7] :/ 8, 15 := 1};
    }
  endclass

  Branch branch = new;
  OrderedBranch ordered = new;
  Weight weighted = new;
  UnequalSupport unequal = new;
  int branch_values[2][2] = '{'{0, 0}, '{0, 0}};
  int ordered_values[2][2] = '{'{0, 0}, '{0, 0}};
  int weight_values[2][2] = '{'{0, 0}, '{0, 0}};
  int selector_values[2] = '{0, 0};
  initial begin
    branch.srandom(27);
    ordered.srandom(27);
    weighted.srandom(99);
    unequal.srandom(27);
    repeat (256) begin
      if (!branch.randomize() || !(branch.value inside {0, 15}) ||
          !ordered.randomize() || !(ordered.value inside {0, 15}) ||
          !weighted.randomize() || !(weighted.value inside {0, 4}) ||
          !unequal.randomize() ||
          (unequal.choose && !(unequal.value inside {0, 15})) ||
          (!unequal.choose && !(unequal.value inside {[0:7], 15})))
        $fatal(1, "distribution escaped its support");
      branch_values[branch.choose][branch.value != 0]++;
      ordered_values[ordered.choose][ordered.value != 0]++;
      weight_values[weighted.weight][weighted.value != 0]++;
      selector_values[unequal.choose]++;
    end
    $display("branch=%0d,%0d;%0d,%0d",
             branch_values[0][0], branch_values[0][1],
             branch_values[1][0], branch_values[1][1]);
    $display("ordered=%0d,%0d;%0d,%0d",
             ordered_values[0][0], ordered_values[0][1],
             ordered_values[1][0], ordered_values[1][1]);
    $display("weight=%0d,%0d;%0d,%0d",
             weight_values[0][0], weight_values[0][1],
             weight_values[1][0], weight_values[1][1]);
    $display("selector=%0d,%0d", selector_values[0], selector_values[1]);
    $finish;
  end
endmodule

// CHECK: branch=111,7;14,124
// CHECK-NEXT: ordered=117,12;18,109
// CHECK-NEXT: weight=78,0;10,168
// CHECK-NEXT: selector=215,41
