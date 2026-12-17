// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.6.2, 9.7: a fork child calls the function whose block
// spawned it, and that call disables the block. The child ends as a killed
// process at its next wait at the latest, not at the end of its loop.

// CHECK: 12 beats=1 KILLED
// CHECK-NEXT: 42 beats=1 KILLED
// CHECK-NOT: {{.}}
module top;
  class Service;
    process child;
    int busy = 0, beats = 0;
    function void start();
      begin : scope
        if (busy) disable start.scope;
        busy = 1;
        fork
          begin
            child = process::self();
            forever begin
              #5 beats++;
              start();
              if (beats == 4) break;
            end
            $display("BAD loop ended");
          end
        join_none
      end
    endfunction
  endclass

  initial begin
    automatic Service service = new;
    service.start();
    #12 $display("%0t beats=%0d %s", $time, service.beats,
                 service.child.status().name());
    #30 $display("%0t beats=%0d %s", $time, service.beats,
                 service.child.status().name());
    $finish(0);
  end
endmodule
