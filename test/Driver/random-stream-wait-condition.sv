// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The condition of an event control belongs to the process that waits, and
// draws from its RNG, also when another process changes the clock (IEEE
// 1800-2023 18.14.1, 18.14.2). So both modules draw the same values.
module tested_by_wait(input bit clk);
  int draws[$];
  function automatic bit draw(); draws.push_back($urandom); return draws[$][0]; endfunction
  always @(posedge clk iff draw());
endmodule

module tested_by_statement(input bit clk);
  int draws[$];
  function automatic bit draw(); draws.push_back($urandom); return draws[$][0]; endfunction
  always begin
    @(posedge clk);
    if (draw()) begin end
  end
endmodule

module top;
  bit clk;
  tested_by_wait w(clk);
  tested_by_statement s(clk);
  always #5 clk = !clk;
  initial #40 begin
    $display("draws=%0d equal=%b", w.draws.size(), w.draws == s.draws);
    $finish(0);
  end
endmodule

// CHECK: draws=4 equal=1
