// RUN: talos -O0 %s -o %t.o0 && %t.o0 +file=%t.dat | FileCheck %s
// RUN: talos -O3 %s -o %t && %t +file=%t.dat | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen +file=%t.dat | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc +file=%t.dat | FileCheck %s

// IEEE 1800-2023 21.2.3: $monitoroff turns the display off and $monitoron
// displays at once. A list that is registered while the display is off
// evaluates none of its arguments before that.
module top;
  int x, fd;
  bit y;
  string path;
  // Reading a character shows how often the argument was evaluated.
  function automatic int take(input bit i);
    return $fgetc(fd) + i;
  endfunction
  function automatic int log(input int v);
    $display("I %0d", v);
    return v;
  endfunction
  initial begin
    $monitoroff;
    $monitor("%0d: %0d", $time, log(x));
    #1 x = 1;
    #1 $display("ON");
    $monitoron;
    #1 x = 2;
    #1 $monitor("again %0d: %0d", $time, log(x));
    $monitoroff;
    #1 x = 3;
    #1 $display("ON");
    $monitoron;
    #1 if (!$value$plusargs("file=%s", path))
      path = "input.dat";
    fd = $fopen(path, "w");
    $fwrite(fd, "ABCDEF");
    $fclose(fd);
    fd = $fopen(path, "r");
    $monitoroff;
    $monitor("char %c", take(y));
    #1 $display("off %0d", $ftell(fd));
    $monitoron;
    #1 $display("END %0d", $ftell(fd));
    $fclose(fd);
    $finish(0);
  end
endmodule

// CHECK-NOT: I
// CHECK: ON
// CHECK-NEXT: I 1
// CHECK-NEXT: 2: 1
// CHECK-NEXT: I 2
// CHECK-NEXT: 3: 2
// CHECK-NEXT: ON
// CHECK-NEXT: I 3
// CHECK-NEXT: again 6: 3
// CHECK-NEXT: off 0
// CHECK-NEXT: char A
// CHECK-NEXT: END 1
// CHECK-NOT: I
