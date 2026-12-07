// A reader opens the file immediately after $dumpfile. Without a flush, close
// can compact if the reader releases it. A live flush preserves the fixed IDs.
// FIXED: $var reg 8 [[A:!]] a [7:0] $end
// FIXED-NEXT: $var reg 8 [[B:"]] b [7:0] $end
// FIXED-NEXT: $var reg 8 [[C:#]] c [7:0] $end
// FIXED-NEXT: $var reg 8 $ twin [7:0] $end
// COMPACT: $var reg 8 [[A:[^ ]+]] a [7:0] $end
// COMPACT-NEXT: $var reg 8 [[B:[^ ]+]] b [7:0] $end
// COMPACT-NEXT: $var reg 8 [[C:[^ ]+]] c [7:0] $end
// COMPACT-NEXT: $var reg 8 [[A]] twin [7:0] $end
// CHECK: #0
// CHECK-COUNT-128: {{^#[0-9]+$}}
// CHECK: b0 [[A]]
// CHECK: #129
// CHECK-DAG: b111 [[B]]
// CHECK: #130
// CHECK-COUNT-127: {{^#[0-9]+$}}
// CHECK: b11111111 [[A]]
// CHECK: #258
// CHECK-DAG: b1001 [[C]]
// CHECK: #259
// CHECK-DAG: b11111111 [[A]]
// CHECK-DAG: b1000 [[B]]
// CHECK-DAG: b1010 [[C]]

module top;
  logic [7:0] a=0, b=0, c=0, twin=0;
  import "DPI-C" function int hold_empty_waveform();
  import "DPI-C" function int has_fixed_frame(input int timestamp);
  import "DPI-C" function int release_waveform();
  initial begin
    $dumpfile("waves.vcd");
    if (!hold_empty_waveform())
      $fatal(0, "could not hold the empty waveform file");
    $dumpvars(0, top);
    for (int i = 1; i <= 259; i++) begin
      #1;
      if ((i == 130 || i == 259) && $test$plusargs("FLUSH")) begin
        $dumpflush;
        if (!has_fixed_frame(i - 1))
          $fatal(0, "sample %0d missing from the flushed fixed-ID trace", i - 1);
      end
      if (i == 259 && $test$plusargs("RELEASE")) begin
        if (!release_waveform())
          $fatal(0, "could not release the live reader");
      end
      a = ~a;
      twin = a;
      if (i < 129) b = a;
      else if (i == 129) b = 7;
      else if (i == 259) b = 8;
      if (i < 258) c = a;
      else if (i == 258) c = 9;
      else c = 10;
    end
    #1 $finish;
  end
endmodule
