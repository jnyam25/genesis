/**
 * Station fault codes (twin/src/events.ts FaultCode), with short labels for
 * the bench override toggles. Keep in step with the twin.
 */
export const FAULT_LABELS: Array<{ code: number; label: string }> = [
  { code: 1, label: "Label applicator" },
  { code: 2, label: "Barcode scanner" },
  { code: 3, label: "Arm servo" },
  { code: 4, label: "Arm: no lid picked" },
  { code: 5, label: "Arm: lid lost" },
  { code: 6, label: "Sort sensor" },
  { code: 7, label: "Scanner node offline" },
  { code: 8, label: "Station node offline" },
];

export const faultLabel = (code: number): string => FAULT_LABELS.find((f) => f.code === code)?.label ?? `Fault ${code}`;
