// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto --coverage=functional %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 19.10 and 19.11 (lrm-2023.txt:39789–39805,
// 40366–40389) use covered bins and item weights to compute coverage.
module top;
  covergroup CG with function sample(int value, bit second);
    option.per_instance = 1;
    cp: coverpoint value { bins entries[] = {[0:3]}; }
    other: coverpoint second { bins low = {0}; bins high = {1}; }
  endgroup
  CG group_handle, second_handle;

  task automatic show_counts(string phase);
    int point_covered, point_total, group_covered, group_total;
    real point_percentage, group_percentage;
    point_percentage = group_handle.cp.get_inst_coverage(point_covered,
                                                           point_total);
    group_percentage = group_handle.get_inst_coverage(group_covered,
                                                        group_total);
    $display("%s point=%0d/%0d %0.2f group=%0d/%0d %0.2f", phase,
             point_covered, point_total, point_percentage,
             group_covered, group_total, group_percentage);
  endtask

  initial begin
    int type_covered, type_total;
    real type_percentage;
    group_handle = new;
    second_handle = new;
    group_handle.sample(0, 0);
    show_counts("initial");
    show_counts("repeated");
    second_handle.sample(1, 1);
    second_handle.sample(2, 1);
    second_handle.sample(3, 1);
    type_percentage = group_handle.cp.get_coverage(type_covered, type_total);
    $display("type=%0d/%0d %0.2f", type_covered, type_total, type_percentage);
    show_counts("first again");
    group_handle.cp.option.weight = 3;
    show_counts("weight");
    group_handle.option.goal = 30;
    $display("goal=%0d", group_handle.option.goal);
    show_counts("target");
    group_handle.sample(1, 0);
    show_counts("sample");
    group_handle.cp.option.at_least = 2;
    show_counts("point threshold");
    group_handle.option.at_least = 3;
    show_counts("group threshold");
    group_handle.sample(1, 0);
    show_counts("threshold hit");
    $finish;
  end
endmodule

// CHECK: initial point=1/4 25.00 group=2/6 37.50
// CHECK-NEXT: repeated point=1/4 25.00 group=2/6 37.50
// CHECK-NEXT: type=4/8 50.00
// CHECK-NEXT: first again point=1/4 25.00 group=2/6 37.50
// CHECK-NEXT: weight point=1/4 25.00 group=2/6 31.25
// CHECK-NEXT: goal=30
// CHECK-NEXT: target point=1/4 25.00 group=2/6 31.25
// CHECK-NEXT: sample point=2/4 50.00 group=3/6 50.00
// CHECK-NEXT: point threshold point=0/4 0.00 group=1/6 12.50
// CHECK-NEXT: group threshold point=0/4 0.00 group=0/6 0.00
// CHECK-NEXT: threshold hit point=1/4 25.00 group=2/6 31.25
