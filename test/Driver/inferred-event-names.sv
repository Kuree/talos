// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 9.4.2.2, 15.5.3: the triggers of the events that
// the text names wake the block. always_comb waits for the longest static
// prefix, so a variable index counts both events, and @* always does. An event
// behind a virtual interface wakes nobody, the handle does (25.9).
interface I; event e; endinterface
class C;
  event e;
  int runs;
  task watch(); forever @* begin void'(this.e.triggered); runs++; end endtask
endclass
module top;
  event e[2];
  bit i;
  I a(), b();
  virtual I v=a;
  C p=new;
  int fixed, chosen, call, star, picked, link, starlink;
  function automatic bit fired(); return e[1].triggered; endfunction
  function automatic int sel(bit d); return d; endfunction
  always_comb begin void'(e[1].triggered); fixed++; end
  always_comb begin void'(e[i].triggered); chosen++; end
  always_comb begin void'(fired()); call++; end
  initial #0 forever @* begin void'(e[1].triggered); star++; end
  initial #0 forever @* begin void'(e[sel(i)].triggered); picked++; end
  always_comb begin void'(v.e.triggered); link++; end
  initial #0 forever @* begin void'(v.e.triggered); starlink++; end
  initial p.watch();
  task automatic show();
    #1 $display("%0d %0d %0d | %0d %0d | %0d %0d | %0d",fixed,chosen,call,
                star,picked,link,starlink,p.runs);
  endtask
  initial begin
    show();
    ->e[0]; show();
    ->e[1]; show();
    ->a.e; show();
    v=b; ->p.e; show();
    ->b.e; i=1; show();
    $finish(0);
  end
endmodule
// CHECK: 1 1 1 | 0 0 | 1 0 | 0
// CHECK-NEXT: 1 2 1 | 1 1 | 1 0 | 0
// CHECK-NEXT: 2 3 2 | 2 2 | 1 0 | 0
// CHECK-NEXT: 2 3 2 | 2 2 | 1 0 | 0
// CHECK-NEXT: 2 3 2 | 2 2 | 2 1 | 1
// CHECK-NEXT: 2 4 2 | 2 3 | 2 1 | 1
