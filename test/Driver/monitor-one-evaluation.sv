// RUN: talos -O0 %s -o %t.o0 && %t.o0 +file=%t.dat | FileCheck %s
// RUN: talos -O3 %s -o %t && %t +file=%t.dat | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen +file=%t.dat | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc +file=%t.dat | FileCheck %s

// IEEE 1800-2023 21.2.3, 21.3.2: at the end of a time step that changes
// something that the list reads, all arguments are evaluated once, and the line
// shows these values, whatever their types. Each evaluation takes a character
// from the file.
module top;
  typedef int Pair[2];
  typedef struct { byte data; bit mark; } Item;
  int fd;
  bit x, y;
  string path;
  function automatic Pair pair(input bit v);
    return '{$fgetc(fd) + v, 0};
  endfunction
  function automatic Item item(input bit v);
    return '{byte'($fgetc(fd)), v};
  endfunction
  function automatic string text(input bit v);
    return $sformatf("<%c%0d>", $fgetc(fd), v);
  endfunction
  function automatic real number(input bit v);
    return $fgetc(fd) + 0.5;
  endfunction
  initial begin
    if (!$value$plusargs("file=%s", path))
      path = "input.dat";
    fd = $fopen(path, "w");
    $fwrite(fd, "ABADEFGHIJKLMNOP");
    $fclose(fd);
    fd = $fopen(path, "r");
    // The second character and x together give another value than the first,
    // which the third would not.
    $monitor("%0d: %p", $time, pair(x));
    #1 x = 1;
    #1 $display("used %0d", $ftell(fd));
    $fmonitor(1, "%0d: %p %s %.1f %b", $time, item(x), text(x), number(x), y);
    #1 y = 1;
    #1 $display("used %0d", $ftell(fd));
    $finish(0);
  end
endmodule

// CHECK: 0: '{65, 0}
// CHECK-NEXT: 1: '{67, 0}
// CHECK-NEXT: used 2
// CHECK-NEXT: 2: '{data:65, mark:1} <D1> 69.5 0
// CHECK-NEXT: 3: '{data:70, mark:1} <G1> 72.5 1
// CHECK-NEXT: used 8
