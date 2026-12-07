// RUN: rm -rf %t && mkdir %t && talos -O1 -fno-lto --vpi=off %s -o %t/sim
// RUN: cd %t && %t/sim
// RUN: FileCheck %s < %t/waves.vcd

// IEEE 1800-2023 21.7.5 (lrm-2023.txt:46340-46341): an unpacked structure
// appears as a named fork-join block, and its members appear as the types of
// Table 21-11 (an int member is an integer, lrm-2023.txt:46303). A nested
// unpacked structure is a nested block, a real member is a real, and a packed
// structure stays one vector (lrm-2023.txt:46335). Each element of an
// unpacked array of structures is its own block, and an enum member takes the
// type of its base (lrm-2023.txt:46338). A string has no VCD type, so a string
// member is left out of its block, and a struct holding only a string is left
// out whole, as any variable holding a string already was. The clause names
// only structures, so an unpacked union stays one reg vector, as before.
// $dumpvars with a level keeps a struct's members as part of the variable,
// and $dumpvars naming one struct variable declares just its block.

module child;
  struct {logic flag; int number;} deep;
  int skipped;
  initial begin
    deep = '{0, 2};
    skipped = 3;
    #5 deep.number = 6;
    skipped = 7;
  end
endmodule


module top;
  typedef struct {logic flag; int number;} inner_t;
  typedef enum int {I1 = 1, I2 = 2} int_enum_t;
  typedef enum logic [31:0] {L3 = 3, L4 = 4} logic_enum_t;
  struct {logic flag; int number;} payload;
  struct {bit [3:0] nibble; inner_t inner; real ratio;} outer;
  struct packed {logic [1:0] hi; logic [1:0] lo;} packed_pair;
  inner_t pair [0:1];
  struct {string text; int count;} labeled;
  struct {string text;} only_text;
  struct {int_enum_t e; logic_enum_t l;} enums;
  union {int i; bit [31:0] b;} overlay;
  child c();
  initial begin
    $dumpfile("waves.vcd");
    $dumpvars(1, top);
    $dumpvars(0, top.c.deep);
    payload = '{1, 24};
    outer = '{4'h5, '{1'bx, -3}, 0.5};
    packed_pair = 4'b1001;
    pair[0] = '{1, 7};
    pair[1] = '{0, 8};
    labeled = '{"hi", 9};
    only_text.text = "x";
    enums = '{I1, L3};
    overlay.i = 10;
    #1 payload.flag = 0;
    #1 outer.inner.number = 11;
    #1 pair[1].flag = 1;
    #1 labeled.count = 12;
    labeled.text = "changed";
    only_text.text = "y";
    #2 enums.e = I2;
    #1 overlay.b = 13;
    #1 $finish;
  end
endmodule

// The module scope lists its child scopes, then its variables by name. The
// level leaves out c.skipped; the struct selection brings in c.deep.
// CHECK: $scope module top $end
// CHECK-NEXT: $scope module c $end
// CHECK-NEXT: $scope fork deep $end
// CHECK-NEXT: $var reg 1 [[DEEP_FLAG:[^ ]+]] flag $end
// CHECK-NEXT: $var integer 32 [[DEEP_NUMBER:[^ ]+]] number [31:0] $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $scope fork enums $end
// CHECK-NEXT: $var integer 32 [[ENUM_INT:[^ ]+]] e [31:0] $end
// CHECK-NEXT: $var reg 32 [[ENUM_LOGIC:[^ ]+]] l [31:0] $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $scope fork labeled $end
// CHECK-NEXT: $var integer 32 [[COUNT:[^ ]+]] count [31:0] $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $scope fork outer $end
// CHECK-NEXT: $var reg 4 [[NIBBLE:[^ ]+]] nibble [3:0] $end
// CHECK-NEXT: $scope fork inner $end
// CHECK-NEXT: $var reg 1 [[INNER_FLAG:[^ ]+]] flag $end
// CHECK-NEXT: $var integer 32 [[INNER_NUMBER:[^ ]+]] number [31:0] $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $var real 64 [[RATIO:[^ ]+]] ratio $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $var reg 32 [[OVERLAY:[^ ]+]] overlay [31:0] $end
// CHECK-NEXT: $var reg 4 [[PACKED:[^ ]+]] packed_pair [3:0] $end
// CHECK-NEXT: $scope fork pair[0] $end
// CHECK-NEXT: $var reg 1 [[PAIR0_FLAG:[^ ]+]] flag $end
// CHECK-NEXT: $var integer 32 [[PAIR0_NUMBER:[^ ]+]] number [31:0] $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $scope fork pair[1] $end
// CHECK-NEXT: $var reg 1 [[PAIR1_FLAG:[^ ]+]] flag $end
// CHECK-NEXT: $var integer 32 [[PAIR1_NUMBER:[^ ]+]] number [31:0] $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $scope fork payload $end
// CHECK-NEXT: $var reg 1 [[FLAG:[^ ]+]] flag $end
// CHECK-NEXT: $var integer 32 [[NUMBER:[^ ]+]] number [31:0] $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $upscope $end
// CHECK-NEXT: $enddefinitions $end
// CHECK-NEXT: #0
// CHECK-NEXT: $dumpvars
// CHECK-DAG: {{^}}0[[DEEP_FLAG]]{{$}}
// CHECK-DAG: {{^}}b10 [[DEEP_NUMBER]]{{$}}
// CHECK-DAG: {{^}}b1 [[ENUM_INT]]{{$}}
// CHECK-DAG: {{^}}b11 [[ENUM_LOGIC]]{{$}}
// CHECK-DAG: {{^}}b1001 [[COUNT]]{{$}}
// CHECK-DAG: {{^}}b101 [[NIBBLE]]{{$}}
// CHECK-DAG: {{^}}x[[INNER_FLAG]]{{$}}
// CHECK-DAG: {{^}}b11111111111111111111111111111101 [[INNER_NUMBER]]{{$}}
// CHECK-DAG: {{^}}r0.5 [[RATIO]]{{$}}
// CHECK-DAG: {{^}}b1010 [[OVERLAY]]{{$}}
// CHECK-DAG: {{^}}b1001 [[PACKED]]{{$}}
// CHECK-DAG: {{^}}1[[PAIR0_FLAG]]{{$}}
// CHECK-DAG: {{^}}b111 [[PAIR0_NUMBER]]{{$}}
// CHECK-DAG: {{^}}0[[PAIR1_FLAG]]{{$}}
// CHECK-DAG: {{^}}b1000 [[PAIR1_NUMBER]]{{$}}
// CHECK-DAG: {{^}}1[[FLAG]]{{$}}
// CHECK-DAG: {{^}}b11000 [[NUMBER]]{{$}}
// CHECK: {{^}}$end
// Each later step changes one member, and only that member is written; the
// string assignments at #4 and c.skipped at #5 write nothing.
// CHECK-NEXT: #1
// CHECK-NEXT: {{^}}0[[FLAG]]{{$}}
// CHECK-NEXT: #2
// CHECK-NEXT: {{^}}b1011 [[INNER_NUMBER]]{{$}}
// CHECK-NEXT: #3
// CHECK-NEXT: {{^}}1[[PAIR1_FLAG]]{{$}}
// CHECK-NEXT: #4
// CHECK-NEXT: {{^}}b1100 [[COUNT]]{{$}}
// CHECK-NEXT: #5
// CHECK-NEXT: {{^}}b110 [[DEEP_NUMBER]]{{$}}
// CHECK-NEXT: #6
// CHECK-NEXT: {{^}}b10 [[ENUM_INT]]{{$}}
// CHECK-NEXT: #7
// CHECK-NEXT: {{^}}b1101 [[OVERLAY]]{{$}}
// CHECK-NOT: {{.}}
