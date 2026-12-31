// RUN: talos-opt --split-input-file --verify-diagnostics %s

// Storage order suffices for case equality. All bits belong to members and
// both planes must survive when any member can hold X or Z.
!s = !simulation.unpacked_struct<[#simulation.field<name = "a", type = i8, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = !simulation.logic<8>, ordinal = 1, packedOffset = 0>]>
func.func @bits(%arg: !s) -> !simulation.logic<16> {
  %bits = simulation.aggregate.bits %arg : (!s) -> !simulation.logic<16>
  return %bits : !simulation.logic<16>
}

// -----

func.func @lost_plane(%arg: !simulation.unpacked_array<1 : 0 x !simulation.logic<8>>) {
  // expected-error @+1 {{expected the scalar image of a dense integral aggregate}}
  %bits = simulation.aggregate.bits %arg : (!simulation.unpacked_array<1 : 0 x !simulation.logic<8>>) -> i16
  return
}

// -----

func.func @handles(%arg: !simulation.unpacked_array<1 : 0 x !simulation.string>) {
  // expected-error @+1 {{expected the scalar image of a dense integral aggregate}}
  %bits = simulation.aggregate.bits %arg : (!simulation.unpacked_array<1 : 0 x !simulation.string>) -> i128
  return
}
