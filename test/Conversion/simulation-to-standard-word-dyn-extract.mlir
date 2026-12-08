// RUN: talos-opt %s --convert-talos-sim-values-to-standard --canonicalize \
// RUN:     --cse | FileCheck %s --implicit-check-not=!simulation.logic \
// RUN:       --implicit-check-not=unrealized_conversion_cast

// A variable selection of at most 128 bits from an input wider than 128 bits
// reads only the input words it overlaps and joins neighbouring words with
// funnel shifts; shifting the whole input costs time in its width. Word
// indices are reduced modulo the word count so every extraction is in range.
// IEEE 1800-2023 11.5.1: bits outside the input read 0 (two-state) or x.

// CHECK-LABEL: func.func @bits_byte(
// CHECK-SAME: %[[INPUT:.*]]: i32768, %[[LOW:.*]]: i66) -> i8
// CHECK: %[[CHECKED:.*]] = arith.extsi %[[LOW]] : i66 to i67
// CHECK: %[[ABOVE:.*]] = arith.cmpi sge, %[[CHECKED]], %c-7_i67
// CHECK: %[[BELOW:.*]] = arith.cmpi slt, %[[CHECKED]], %c32768_i67
// CHECK: %[[OVERLAPS:.*]] = arith.andi %[[ABOVE]], %[[BELOW]]
// CHECK: %[[SAFE:.*]] = arith.select %[[OVERLAPS]], %[[CHECKED]], %c0_i67
// CHECK: %[[LOW64:.*]] = arith.trunci %[[SAFE]] : i67 to i64
// CHECK: %[[FIRST:.*]] = arith.shrsi %[[LOW64]], %c6_i64
// CHECK: %[[SHIFT:.*]] = arith.andi %[[LOW64]], %c63_i64
// CHECK: %[[IN0:.*]] = arith.cmpi ult, %[[FIRST]], %c512_i64
// CHECK: %[[INDEX0:.*]] = arith.remui %[[FIRST]], %c512_i64
// CHECK: %[[NEXT:.*]] = arith.addi %[[FIRST]], %c1_i64
// CHECK: %[[IN1:.*]] = arith.cmpi ult, %[[NEXT]], %c512_i64
// CHECK: %[[INDEX1:.*]] = arith.remui %[[NEXT]], %c512_i64
// CHECK: %[[WORDS:.*]] = llvm.bitcast %[[INPUT]] : i32768 to vector<512xi64>
// CHECK: %[[RAW0:.*]] = llvm.extractelement %[[WORDS]][%[[INDEX0]] : i64]
// CHECK: %[[WORD0:.*]] = arith.select %[[IN0]], %[[RAW0]], %c0_i64
// CHECK: %[[RAW1:.*]] = llvm.extractelement %[[WORDS]][%[[INDEX1]] : i64]
// CHECK: %[[WORD1:.*]] = arith.select %[[IN1]], %[[RAW1]], %c0_i64
// CHECK: %[[JOINED:.*]] = llvm.intr.fshr(%[[WORD1]], %[[WORD0]], %[[SHIFT]])
// CHECK: %[[BYTE:.*]] = arith.trunci %[[JOINED]] : i64 to i8
// CHECK: %[[RESULT:.*]] = arith.select %[[OVERLAPS]], %[[BYTE]], %c0_i8
// CHECK: return %[[RESULT]]
func.func @bits_byte(%input: i32768, %low: i66) -> i8 {
  %result = simulation.bits.dyn_extract %input from %low
      : (i32768, i66) -> i8
  return %result : i8
}

// Two result words read three input words. The unknown plane reads x outside
// the input and in bits 300..319 of the last word (the pad word is -2^44),
// and an unknown index selects x.
// CHECK-LABEL: func.func @logic_two_words(
// CHECK-SAME: %[[VALUE:[^:]*]]: i300, %[[UNKNOWN:[^:]*]]: i300, %[[LOW:[^:]*]]: i32, %[[LOW_UNKNOWN:[^:]*]]: i32) -> (i100, i100)
// CHECK-DAG: %[[ONES:.*]] = arith.constant -1 : i64
// CHECK-DAG: %[[PAD:.*]] = arith.constant -17592186044416 : i64
// CHECK: %[[KNOWN:.*]] = arith.cmpi eq, %[[LOW_UNKNOWN]], %c0_i32
// CHECK: %[[OVERLAPS:.*]] = arith.andi %[[KNOWN]],
// CHECK: %[[FIRST:.*]] = arith.shrsi
// CHECK: %[[SHIFT:.*]] = arith.andi %{{.*}}, %c63_i64
// CHECK: %[[IN0:.*]] = arith.cmpi ult, %[[FIRST]], %c5_i64
// CHECK: %[[INDEX0:.*]] = arith.remui %[[FIRST]], %c5_i64
// CHECK: %[[LAST0:.*]] = arith.cmpi eq, %[[FIRST]], %c4_i64
// CHECK: %[[NEXT1:.*]] = arith.addi %[[FIRST]], %c1_i64
// CHECK: %[[IN1:.*]] = arith.cmpi ult, %[[NEXT1]], %c5_i64
// CHECK: %[[INDEX1:.*]] = arith.remui %[[NEXT1]], %c5_i64
// CHECK: %[[LAST1:.*]] = arith.cmpi eq, %[[NEXT1]], %c4_i64
// CHECK: %[[NEXT2:.*]] = arith.addi %[[FIRST]], %c2_i64
// CHECK: %[[IN2:.*]] = arith.cmpi ult, %[[NEXT2]], %c5_i64
// CHECK: %[[INDEX2:.*]] = arith.remui %[[NEXT2]], %c5_i64
// CHECK: %[[LAST2:.*]] = arith.cmpi eq, %[[NEXT2]], %c4_i64
// CHECK: %[[VALUE_WIDE:.*]] = arith.extui %[[VALUE]] : i300 to i320
// CHECK: %[[VALUE_WORDS:.*]] = llvm.bitcast %[[VALUE_WIDE]] : i320 to vector<5xi64>
// CHECK: %[[V_RAW0:.*]] = llvm.extractelement %[[VALUE_WORDS]][%[[INDEX0]] : i64]
// CHECK: %[[V0:.*]] = arith.select %[[IN0]], %[[V_RAW0]], %c0_i64
// CHECK: %[[V_RAW1:.*]] = llvm.extractelement %[[VALUE_WORDS]][%[[INDEX1]] : i64]
// CHECK: %[[V1:.*]] = arith.select %[[IN1]], %[[V_RAW1]], %c0_i64
// CHECK: %[[V_RAW2:.*]] = llvm.extractelement %[[VALUE_WORDS]][%[[INDEX2]] : i64]
// CHECK: %[[V2:.*]] = arith.select %[[IN2]], %[[V_RAW2]], %c0_i64
// CHECK: %[[V_LOW:.*]] = llvm.intr.fshr(%[[V1]], %[[V0]], %[[SHIFT]])
// CHECK: %[[V_LOW_WIDE:.*]] = arith.extui %[[V_LOW]] : i64 to i128
// CHECK: %[[V_HIGH:.*]] = llvm.intr.fshr(%[[V2]], %[[V1]], %[[SHIFT]])
// CHECK: %[[V_HIGH_WIDE:.*]] = arith.extui %[[V_HIGH]] : i64 to i128
// CHECK: %[[V_HIGH_PLACED:.*]] = arith.shli %[[V_HIGH_WIDE]], %c64_i128
// CHECK: %[[V_JOINED:.*]] = arith.ori %[[V_LOW_WIDE]], %[[V_HIGH_PLACED]]
// CHECK: %[[V_BITS:.*]] = arith.trunci %[[V_JOINED]] : i128 to i100
// CHECK: %[[VALUE_RESULT:.*]] = arith.select %[[OVERLAPS]], %[[V_BITS]], %c0_i100
// CHECK: %[[UNKNOWN_WIDE:.*]] = arith.extui %[[UNKNOWN]] : i300 to i320
// CHECK: %[[UNKNOWN_WORDS:.*]] = llvm.bitcast %[[UNKNOWN_WIDE]] : i320 to vector<5xi64>
// CHECK: %[[U_RAW0:.*]] = llvm.extractelement %[[UNKNOWN_WORDS]][%[[INDEX0]] : i64]
// CHECK: %[[U_PAD0:.*]] = arith.select %[[LAST0]], %[[PAD]], %c0_i64
// CHECK: %[[U_PADDED0:.*]] = arith.ori %[[U_RAW0]], %[[U_PAD0]]
// CHECK: %[[U0:.*]] = arith.select %[[IN0]], %[[U_PADDED0]], %[[ONES]]
// CHECK: %[[U_RAW1:.*]] = llvm.extractelement %[[UNKNOWN_WORDS]][%[[INDEX1]] : i64]
// CHECK: %[[U_PAD1:.*]] = arith.select %[[LAST1]], %[[PAD]], %c0_i64
// CHECK: %[[U_PADDED1:.*]] = arith.ori %[[U_RAW1]], %[[U_PAD1]]
// CHECK: %[[U1:.*]] = arith.select %[[IN1]], %[[U_PADDED1]], %[[ONES]]
// CHECK: %[[U_RAW2:.*]] = llvm.extractelement %[[UNKNOWN_WORDS]][%[[INDEX2]] : i64]
// CHECK: %[[U_PAD2:.*]] = arith.select %[[LAST2]], %[[PAD]], %c0_i64
// CHECK: %[[U_PADDED2:.*]] = arith.ori %[[U_RAW2]], %[[U_PAD2]]
// CHECK: %[[U2:.*]] = arith.select %[[IN2]], %[[U_PADDED2]], %[[ONES]]
// CHECK: %[[U_LOW:.*]] = llvm.intr.fshr(%[[U1]], %[[U0]], %[[SHIFT]])
// CHECK: %[[U_LOW_WIDE:.*]] = arith.extui %[[U_LOW]] : i64 to i128
// CHECK: %[[U_HIGH:.*]] = llvm.intr.fshr(%[[U2]], %[[U1]], %[[SHIFT]])
// CHECK: %[[U_HIGH_WIDE:.*]] = arith.extui %[[U_HIGH]] : i64 to i128
// CHECK: %[[U_HIGH_PLACED:.*]] = arith.shli %[[U_HIGH_WIDE]], %c64_i128
// CHECK: %[[U_JOINED:.*]] = arith.ori %[[U_LOW_WIDE]], %[[U_HIGH_PLACED]]
// CHECK: %[[U_BITS:.*]] = arith.trunci %[[U_JOINED]] : i128 to i100
// CHECK: %[[UNKNOWN_RESULT:.*]] = arith.select %[[OVERLAPS]], %[[U_BITS]], %c-1_i100
// CHECK: return %[[VALUE_RESULT]], %[[UNKNOWN_RESULT]]
func.func @logic_two_words(%input: !simulation.logic<300>,
                           %low: !simulation.logic<32>)
    -> !simulation.logic<100> {
  %result = simulation.logic.dyn_extract %input from %low
      : (!simulation.logic<300>, !simulation.logic<32>)
      -> !simulation.logic<100>
  return %result : !simulation.logic<100>
}

// The narrowest input on the word path, and exactly one and two result
// words. A four-state index of a two-state input selects 0 when unknown.
// CHECK-LABEL: func.func @boundaries(
// CHECK-SAME: %[[NARROW:[^:]*]]: i129, %[[WIDE:[^:]*]]: i4096, %{{[^:]*}}: i32, %{{[^:]*}}: i12, %[[INDEX_UNKNOWN:[^:]*]]: i12) -> (i64, i128)
// CHECK: %[[N_OVERLAPS:.*]] = arith.andi
// CHECK: %[[N_SHIFT:.*]] = arith.andi %{{.*}}, %c63_i64
// CHECK: %[[N_WORDS:.*]] = llvm.bitcast %{{.*}} : i192 to vector<3xi64>
// CHECK-COUNT-2: llvm.extractelement %[[N_WORDS]]
// CHECK-NOT: llvm.extractelement %[[N_WORDS]]
// CHECK: %[[N_JOINED:.*]] = llvm.intr.fshr(%{{.*}}, %{{.*}}, %[[N_SHIFT]])
// CHECK-NEXT: %[[N_RESULT:.*]] = arith.select %[[N_OVERLAPS]], %[[N_JOINED]], %c0_i64 : i64
// CHECK: %[[KNOWN:.*]] = arith.cmpi eq, %[[INDEX_UNKNOWN]], %c0_i12
// CHECK: %[[W_OVERLAPS:.*]] = arith.andi %[[KNOWN]],
// CHECK: %[[W_WORDS:.*]] = llvm.bitcast %[[WIDE]] : i4096 to vector<64xi64>
// CHECK-COUNT-3: llvm.extractelement %[[W_WORDS]]
// CHECK-COUNT-2: llvm.intr.fshr
// CHECK: %[[W_JOINED:.*]] = arith.ori %{{.*}}, %{{.*}} : i128
// CHECK-NEXT: %[[W_RESULT:.*]] = arith.select %[[W_OVERLAPS]], %[[W_JOINED]], %c0_i128 : i128
// CHECK: return %[[N_RESULT]], %[[W_RESULT]]
func.func @boundaries(%narrow: i129, %wide: i4096, %low: i32,
                      %fourStateLow: !simulation.logic<12>) -> (i64, i128) {
  %word = simulation.bits.dyn_extract %narrow from %low : (i129, i32) -> i64
  %pair = simulation.bits.dyn_extract %wide from %fourStateLow
      : (i4096, !simulation.logic<12>) -> i128
  return %word, %pair : i64, i128
}

// A constant index, a 128-bit input and a result wider than 128 bits keep
// the guarded shift.
// CHECK-LABEL: func.func @shifts(
// CHECK-NOT: llvm.extractelement
// CHECK-COUNT-3: arith.shrui
// CHECK-NOT: llvm.extractelement
// CHECK: return
func.func @shifts(%wide: i300, %narrow: i128, %low: i32) -> (i8, i8, i129) {
  %c5 = arith.constant 5 : i32
  %constant = simulation.bits.dyn_extract %wide from %c5 : (i300, i32) -> i8
  %narrow_input = simulation.bits.dyn_extract %narrow from %low
      : (i128, i32) -> i8
  %wide_result = simulation.bits.dyn_extract %wide from %low
      : (i300, i32) -> i129
  return %constant, %narrow_input, %wide_result : i8, i8, i129
}
