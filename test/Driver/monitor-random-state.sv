// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O0 %s -o %t.O0 && %t.O0 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A monitor that reads the random state of a process displays when that state
// or another value that it reads changes, and in no other time step, although
// each evaluation draws another number (IEEE 1800-2023 18.13.3 to 18.13.5,
// 18.14, 21.2.3).
module top;
  process parent, child;
  bit v, w, junk;
  string saved;
  function automatic string state(process p);
    return p.get_randstate();
  endfunction
  function automatic int unsigned draw();
    return $urandom();
  endfunction
  initial begin
    fork
      begin
        child = process::self();
        #100;
      end
    join_none
    #0 parent = process::self();
    $fmonitor(1, "%0t quiet %b %s %h", $time, v, state(parent), draw());
    $fmonitor(1, "%0t child %b %s %h", $time, w, state(child), draw());
    #1 v = 1;
    #1 junk = !junk;
    #1 child.srandom(5);
    #1 child.srandom(5);
    #1 saved = child.get_randstate();
    child.srandom(6);
    #1 child.set_randstate(saved);
    #1 child.kill();
    #1 junk = !junk;
    #1 child.srandom(7);
    #1 junk = !junk;
    #1 void'($urandom());
    #1 $display("done");
    $finish(0);
  end
endmodule
// CHECK: {{^}}0 quiet 0 {{.*$}}
// CHECK-NEXT: {{^}}0 child 0 {{.*$}}
// CHECK-NEXT: {{^}}1 quiet 1 {{.*$}}
// CHECK-NEXT: {{^}}3 child 0 {{.*$}}
// CHECK-NEXT: {{^}}5 child 0 {{.*$}}
// CHECK-NEXT: {{^}}6 child 0 {{.*$}}
// CHECK-NEXT: {{^}}9 child 0 {{.*$}}
// CHECK-NEXT: {{^}}11 quiet 1 {{.*$}}
// CHECK-NEXT: done
