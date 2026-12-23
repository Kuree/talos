// RUN: rm -rf %t && mkdir %t
// RUN: talos -O3 --execution-tier=native -DCONTROL %s -o %t/control
// RUN: %t/control | FileCheck %s
// RUN: talos -O3 --execution-tier=native %s -o %t/plain
// RUN: %t/plain | FileCheck %s

// IEEE 1800-2023 16.14.1, 16.14.8, 20.11: each attempt reports once, with the
// action state of the tick it started on, however many attempts end together,
// wait in a state that repeats, or wait in one of many states.
// CHECK: checked 5 bad 0
// CHECK-NOT: {{.}}
module top;
  localparam int ticks = 400;
  bit clk, a, b;
  bit [ticks+2:0] as, bs, nonvacuous, vacuous, failing;
  bit nonvacuousOn = 1, vacuousOn = 1, failOn = 1;
  int tick, passes[5], fails[5];
  default clocking cb @(posedge clk);
  endclocking

  one: assert property (a |-> nexttime nexttime b) passes[0]++;
    else fails[0]++;
  several: assert property (a |-> not not (##[1:3] b)) passes[1]++;
    else fails[1]++;
  long_wait: assert property (a |-> not not (##[1:40] b)) passes[2]++;
    else fails[2]++;
  unbounded: assert property (not not (a |-> s_eventually b)) passes[3]++;
    else fails[3]++;
  until_fails: assert property (not not (b until !a)) passes[4]++;
    else fails[4]++;

  // Counts the reports of `a |-> ##[low:high] b` for one attempt.
  function automatic void expectRange(int at, low, high, bit needed,
                                      ref int pass, ref int fail);
    if (!as[at]) begin
      pass += int'(vacuous[at]);
      return;
    end
    for (int i = at + low; i <= at + high && i < ticks; i++)
      if (bs[i]) begin
        pass += int'(nonvacuous[at]);
        return;
      end
    if (at + high < ticks || needed) fail += int'(failing[at]);
    else pass += int'(nonvacuous[at]);
  endfunction
  function automatic void expectUntil(int at, ref int pass, ref int fail);
    for (int i = at; i < ticks; i++)
      if (!as[i]) begin
        pass += int'(nonvacuous[at]);
        return;
      end else if (!bs[i]) begin
        fail += int'(failing[at]);
        return;
      end
    pass += int'(nonvacuous[at]);
  endfunction

  initial begin
    process p;
    p = process::self();
    p.srandom(7);
    for (tick = 0; tick < ticks; tick++) begin
      a = $urandom_range(3) != 0;
      b = tick % 100 < 50 && $urandom_range(3) == 0;
      if (tick % 100 >= 90) b = 1;
`ifdef CONTROL
      case ($urandom_range(9))
        0: begin $assertvacuousoff; vacuousOn = 0; end
        1: begin $assertpassoff; vacuousOn = 0; nonvacuousOn = 0; end
        2: begin $assertnonvacuouson; nonvacuousOn = 1; end
        3: begin $assertpasson; vacuousOn = 1; nonvacuousOn = 1; end
        4: begin $assertfailoff; failOn = 0; end
        5: begin $assertfailon; failOn = 1; end
        default: ;
      endcase
`endif
      as[tick] = a;
      bs[tick] = b;
      nonvacuous[tick] = nonvacuousOn;
      vacuous[tick] = vacuousOn;
      failing[tick] = failOn;
      #5 clk = 1;
      #5 clk = 0;
    end
    $finish(0);
  end
  final begin
    int pass[5], fail[5], bad;
    for (int at = 0; at < ticks; at++) begin
      expectRange(at, 1, 3, 0, pass[1], fail[1]);
      expectRange(at, 1, 40, 0, pass[2], fail[2]);
      expectRange(at, 0, ticks, 1, pass[3], fail[3]);
      expectUntil(at, pass[4], fail[4]);
      if (!as[at] || at + 2 >= ticks) pass[0] += int'(vacuous[at]);
      else if (bs[at+2]) pass[0] += int'(nonvacuous[at]);
      else fail[0] += int'(failing[at]);
    end
    for (int i = 0; i < 5; i++)
      if (pass[i] != passes[i] || fail[i] != fails[i]) begin
        bad++;
        $display("%0d: %0d/%0d passes %0d/%0d fails", i, passes[i], pass[i],
                 fails[i], fail[i]);
      end
    $display("checked 5 bad %0d", bad);
  end
endmodule
