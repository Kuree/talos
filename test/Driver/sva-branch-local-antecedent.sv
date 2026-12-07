// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.10 and 16.12.7 (lrm-2023.txt:28466–28472,
// 28961–28969) carry each matching branch's local values into its consequent.
module top;
  bit clk, req, answer;
  int a, b, result, failures, passes, single_hits;
  bit flow_clk, flow_launch, flow_left, flow_right;
  int flow_input, flow_override, flow_result, flow_passes, flow_failures;
  int flow_fail_count[4], flow_pass_count[4];
  property branched;
    int saved;
    @(posedge clk)
      ((req, saved = a) or (answer, saved = b)) |=> result == saved;
  endproperty
  assert property (branched) passes++; else failures++;

  property single_branch;
    int saved;
    @(posedge clk) (req, saved = a) ##1 result == saved;
  endproperty
  cover property (single_branch) single_hits++;

  task tick;
    #1 clk = 1;
    #1 clk = 0;
  endtask

  // A matching thread keeps its incoming value unless it assigns its
  // own value in the or (LRM 28446–28450, 28467–28472).
  property incoming;
    int saved;
    @(posedge flow_clk)
      (flow_launch, saved = flow_input)
        ##1 ((flow_left, saved = flow_override) or flow_right)
        |=> flow_result == saved;
  endproperty
  assert property (incoming) flow_passes++; else flow_failures++;

  task automatic flow_tick;
    #1 flow_clk = 1;
    #1 flow_clk = 0;
  endtask

  task automatic flow_attempt(input bit left_on, input bit right_on,
                              input int actual_result);
    flow_launch = 1;
    flow_left = left_on;
    flow_right = right_on;
    flow_input = 10;
    flow_override = 20;
    flow_result = actual_result;
    flow_tick();
    flow_launch = 0;
    flow_input = 99;
    flow_tick();
    flow_tick();
  endtask

  initial begin
    flow_attempt(1, 1, 20);
    flow_fail_count[0] = flow_failures; flow_pass_count[0] = flow_passes;
    flow_attempt(1, 1, 10);
    flow_fail_count[1] = flow_failures; flow_pass_count[1] = flow_passes;
    flow_attempt(0, 1, 10);
    flow_fail_count[2] = flow_failures; flow_pass_count[2] = flow_passes;
    flow_attempt(1, 0, 20);
    flow_fail_count[3] = flow_failures; flow_pass_count[3] = flow_passes;
    $display("flow failures=%0d,%0d,%0d,%0d passes=%0d,%0d,%0d,%0d",
             flow_fail_count[0], flow_fail_count[1], flow_fail_count[2],
             flow_fail_count[3], flow_pass_count[0], flow_pass_count[1],
             flow_pass_count[2], flow_pass_count[3]);
  end

  initial begin
    req = 1; answer = 1; a = 21; b = 22;
    tick();
    req = 0; answer = 0; result = 22;
    tick();
    $display("right matches failures=%0d passes=%0d", failures, passes);
    req = 1; answer = 1; a = 31; b = 32;
    tick();
    req = 0; answer = 0; result = 31;
    tick();
    $display("left matches failures=%0d passes=%0d", failures, passes);
    req = 1; answer = 1; a = 41; b = 41;
    tick();
    req = 0; answer = 0; result = 41;
    tick();
    $display("both match failures=%0d passes=%0d", failures, passes);
    req = 1; a = 51;
    tick();
    req = 0; result = 51;
    tick();
    $display("left only failures=%0d passes=%0d", failures, passes);
    answer = 1; b = 62;
    tick();
    answer = 0; result = 61;
    tick();
    $display("right only failures=%0d passes=%0d", failures, passes);
    $display("single branch hits=%0d", single_hits);
    #6 $finish;
  end
endmodule

// Each second clock starts one new vacuous attempt. The matching
// consequents add one pass per antecedent evaluation.
// CHECK: right matches failures=1 passes=1
// CHECK-NEXT: left matches failures=2 passes=2
// CHECK-NEXT: both match failures=2 passes=4
// CHECK-NEXT: left only failures=2 passes=6
// CHECK-NEXT: right only failures=3 passes=7
// CHECK-NEXT: single branch hits=3
// CHECK-NEXT: flow failures=1,2,2,2 passes=2,4,7,10
