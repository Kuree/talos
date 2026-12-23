// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// IEEE 1800-2023 13.5.3, 19.3, 19.8.1: the default of a formal of a covergroup
// or of its sample method may be of another width and type than a packed array
// formal, to which it is converted.
module top;
  int value;
  covergroup sampled with function sample(
      int first, bit [3:0] two = 2, logic [3:0] three = 3,
      bit signed [2:0] minus = -1, logic [7:0] cut = 261);
    two_point: coverpoint two { bins hit = {2}; bins actual = {4}; }
    three_point: coverpoint three { bins hit = {3}; }
    minus_point: coverpoint minus { bins hit = {-1}; }
    cut_point: coverpoint cut { bins hit = {5}; }
  endgroup
  covergroup constructed(bit [3:0] two = 2, logic signed [3:0] minus = -2);
    point: coverpoint value { bins a = {two}; bins b = {minus}; }
  endgroup
  sampled s = new;
  constructed c = new;

  initial begin
    s.sample(0);
    $display("%.0f %.0f %.0f %.0f", s.two_point.get_inst_coverage(),
             s.three_point.get_inst_coverage(),
             s.minus_point.get_inst_coverage(),
             s.cut_point.get_inst_coverage());
    s.sample(0, 4);
    $display("%.0f", s.two_point.get_inst_coverage());
    value = 2;
    c.sample();
    $display("%.0f", c.get_inst_coverage());
    value = -2;
    c.sample();
    $display("%.0f", c.get_inst_coverage());
  end
endmodule

// CHECK: 50 100 100 100
// CHECK-NEXT: 100
// CHECK-NEXT: 50
// CHECK-NEXT: 100
