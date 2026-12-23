// A transition item may be any expression, also a unary, binary or
// conditional one, beside real value ranges (IEEE 1800-2023 19.5.2).
// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

module top;
  parameter int P = 3;
  int z;
  logic signed [7:0] s;

  function automatic int sum(int a, int b);
    return a + b;
  endfunction

  covergroup group(int k);
    miss: coverpoint z { bins t = (P + 3 => 4); }
    negative: coverpoint s { bins t = (-P => +P); }
    cast: coverpoint z { bins t = (8'(259) => int'(P + 1)); }
    condition: coverpoint z { bins t = (P == 3 ? 3 : 5 => P > 9 ? 1 : 4); }
    call: coverpoint z { bins t = (sum(1, 2) => sum(P, 1)); }
    formal: coverpoint z { bins t = (k => k + 1); }
    list: coverpoint z { bins t = (P - 2, P => P + 1, [P + 4 : P + 5]); }
    repeated: coverpoint z { bins t = (P - 2 => P + 0 [* P - 1] => P + 1); }
    goto_: coverpoint z { bins t = (P - 2 => P + 0 [-> 2] => P + 1); }
    later: coverpoint z { bins t = (P - 2 => P + 0 [= 2] => P + 1); }
    sets: coverpoint z { bins t[] = (P => P + 1), (P + 4 => P + 5); }
    wild: coverpoint z[3:0] {
      wildcard bins t = (4'b001x | 4'b0000 => {2'b01, 2'b0x});
    }
    ignored: coverpoint z {
      bins t[] = (P => P + 1), (P + 4 => P + 5);
      ignore_bins g = (P + 4 => P + 5);
    }
    illegal: coverpoint z {
      bins t = (P => P + 1);
      illegal_bins g = (P - 2 => P + 1);
    }
    crossed: cross sets, formal { bins q = binsof (sets.t); }
  endgroup

  group g = new(3);

  initial begin
    static int values[4] = '{1, 3, 3, 4};
    foreach (values[i]) begin
      z = values[i];
      s = i == 0 ? -3 : 3;
      g.sample();
    end
    $display("miss %.0f", g.miss.get_inst_coverage());
    $display("negative %.0f", g.negative.get_inst_coverage());
    $display("cast %.0f", g.cast.get_inst_coverage());
    $display("condition %.0f", g.condition.get_inst_coverage());
    $display("call %.0f", g.call.get_inst_coverage());
    $display("formal %.0f", g.formal.get_inst_coverage());
    $display("list %.0f", g.list.get_inst_coverage());
    $display("repeated %.0f", g.repeated.get_inst_coverage());
    $display("goto %.0f", g.goto_.get_inst_coverage());
    $display("later %.0f", g.later.get_inst_coverage());
    $display("sets %.0f", g.sets.get_inst_coverage());
    $display("wild %.0f", g.wild.get_inst_coverage());
    $display("ignored %.0f", g.ignored.get_inst_coverage());
    $display("illegal %.0f", g.illegal.get_inst_coverage());
    $display("crossed %.0f", g.crossed.get_inst_coverage());
  end
endmodule

// CHECK: miss 0
// CHECK-NEXT: negative 100
// CHECK-NEXT: cast 100
// CHECK-NEXT: condition 100
// CHECK-NEXT: call 100
// CHECK-NEXT: formal 100
// CHECK-NEXT: list 100
// CHECK-NEXT: repeated 100
// CHECK-NEXT: goto 100
// CHECK-NEXT: later 100
// CHECK-NEXT: sets 50
// CHECK-NEXT: wild 100
// CHECK-NEXT: ignored 100
// CHECK-NEXT: illegal 100
// CHECK-NEXT: crossed 100
