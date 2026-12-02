export type WasteCategory = 'METAL' | 'DRY' | 'WET' | 'SANITARY';

export type AiClassification = 'NONE' | 'DRY' | 'WET' | 'UNKNOWN' | 'CONFLICT';

export type AiValidity = 'IDLE' | 'VALID' | 'UNKNOWN' | 'CONFLICT';

export type ConnectionState = 'disconnected' | 'connecting' | 'connected' | 'error';

export type SortStage =
  | 'IDLE'
  | 'OBJECT_DETECTED'
  | 'CHECKING_AI'
  | 'CHECKING_METAL'
  | 'SORTING'
  | 'AI_ERROR'
  | 'RETURNING_HOME';

export interface ChamberCounts {
  METAL: number;
  DRY: number;
  WET: number;
  SANITARY: number;
}

export interface SegregationEvent {
  id: string;
  category: WasteCategory | 'ERROR';
  chamberLabel: string;
  resultLabel: string;
  servo1Angle: number;
  servo2Angle: number;
  servo3Angle: number;
  distanceCm: number | null;
  aiClassification: AiClassification;
  aiValidity: AiValidity;
  metalAdc: number | null;
  metalDetected: boolean;
  timestamp: string;
  isoTime: string;
  source: 'arduino' | 'demo' | 'test';
  rawLine: string;
}

export interface SerialLogEntry {
  id: string;
  direction: 'rx' | 'tx' | 'sys';
  text: string;
  timestamp: string;
  category?: WasteCategory | 'ERROR';
}

export interface HardwareConfig {
  minDistanceCm: number;
  maxDistanceCm: number;
  s1Wet: number;
  s1Home: number;
  s1DryPass: number;
  s1Sanitary: number;
  s2Dry: number;
  s2Home: number;
  s2Metal: number;
  s3Home: number;
  s3Wet: number;
}

export const DEFAULT_HARDWARE_CONFIG: HardwareConfig = {
  minDistanceCm: 4,
  maxDistanceCm: 12,
  s1Wet: 30,
  s1Home: 90,
  s1DryPass: 140,
  s1Sanitary: 55,
  s2Dry: 40,
  s2Home: 90,
  s2Metal: 140,
  s3Home: 90,
  s3Wet: 150,
};

export interface HardwareSnapshot {
  distanceCm: number | null;
  minDistanceCm: number;
  maxDistanceCm: number;
  aiDryActive: boolean | null;
  aiWetActive: boolean | null;
  aiClassification: AiClassification;
  aiValidity: AiValidity;
  metalAdc: number | null;
  metalThreshold: number;
  metalContact: boolean;
  metalLatched: boolean;
  servo1Angle: number; // Pin D9: Main Wet / Dry Pass
  servo2Angle: number; // Pin D10: Stage 2 Dry / Metal
  servo3Angle: number; // Pin D11: Wet-Side Diverter
  stage: SortStage;
  lastCategory: WasteCategory | null;
  lastEventTimestamp: string | null;
  lastErrorReason: string | null;
  errorCount: number;
}

export interface CategoryMeta {
  id: WasteCategory;
  label: string;
  chamberName: string;
  servo1Target: number;
  servo2Target: number;
  servo3Target: number;
  routeLabel: string;
  description: string;
  accentText: string;
  accentBg: string;
  accentBorder: string;
  barColor: string;
  strokeHex: string;
  glowStyle: string;
}

export const CATEGORY_META: Record<WasteCategory, CategoryMeta> = {
  METAL: {
    id: 'METAL',
    label: 'Metal',
    chamberName: 'Metal Chamber',
    servo1Target: 90,
    servo2Target: 140,
    servo3Target: 90,
    routeLabel: 'S1 140°→90° · D10 140°',
    description: 'WitBlox AI DRY -> D9 Homed -> D10 Metal divert',
    accentText: 'text-amber-400',
    accentBg: 'bg-amber-500/10',
    accentBorder: 'border-amber-400/50',
    barColor: 'bg-amber-400',
    strokeHex: '#F59E0B',
    glowStyle: '0 0 28px rgba(245, 158, 11, 0.22)',
  },
  DRY: {
    id: 'DRY',
    label: 'Dry',
    chamberName: 'Dry Chamber',
    servo1Target: 90,
    servo2Target: 40,
    servo3Target: 90,
    routeLabel: 'S1 140°→90° · D10 40°',
    description: 'WitBlox AI DRY -> D9 Homed -> D10 Dry divert',
    accentText: 'text-emerald-400',
    accentBg: 'bg-emerald-500/10',
    accentBorder: 'border-emerald-400/50',
    barColor: 'bg-emerald-400',
    strokeHex: '#10B981',
    glowStyle: '0 0 28px rgba(16, 185, 129, 0.22)',
  },
  WET: {
    id: 'WET',
    label: 'Wet',
    chamberName: 'Wet Chamber',
    servo1Target: 90,
    servo2Target: 90,
    servo3Target: 150,
    routeLabel: 'S1 30°→90° · D11 150°',
    description: 'WitBlox AI WET -> D9 30°→90° -> D11 Wet divert',
    accentText: 'text-sky-400',
    accentBg: 'bg-sky-500/10',
    accentBorder: 'border-sky-400/50',
    barColor: 'bg-sky-400',
    strokeHex: '#38BDF8',
    glowStyle: '0 0 28px rgba(56, 189, 248, 0.22)',
  },
  SANITARY: {
    id: 'SANITARY',
    label: 'Sanitary',
    chamberName: 'Sanitary Chamber',
    servo1Target: 55,
    servo2Target: 90,
    servo3Target: 90,
    routeLabel: 'S1 55° · D10/D11 90°',
    description: 'Optional 4-way sanitary chute on Servo 1 (D9)',
    accentText: 'text-violet-400',
    accentBg: 'bg-violet-500/10',
    accentBorder: 'border-violet-400/50',
    barColor: 'bg-violet-400',
    strokeHex: '#A78BFA',
    glowStyle: '0 0 28px rgba(167, 139, 250, 0.22)',
  },
};
