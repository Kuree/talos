// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s

module top;
  typedef struct { real q[$]; } record_t;
  record_t s = '{'{1.0}};
  int hits;
  always @* if ($time && s.q.size()) hits++;
  task automatic set(ref record_t arg);
    arg = arg;
  endtask
  task automatic give(output record_t arg);
    arg = s;
  endtask
  initial begin
    #1 set(s);
    #1 $write("%0d ", hits);
    #1 give(s);
    #1 $display("%0d", hits);
    // CHECK: 0 0
  end
endmodule
