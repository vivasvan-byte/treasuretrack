export interface ManifestEntry {
  id: string;
  source_file: string;
  clue: string;
  map: string;
  clue_width: number;
  clue_height: number;
  map_width: number;
  map_height: number;
}

export interface ManifestData {
  version: number;
  generated_at: string;
  total_entries: number;
  entries: ManifestEntry[];
}

export interface MatchResult {
  found: boolean;
  id: string;
  confidence: number;
  inliers: number;
  goodMatches: number;
  ssim: number;
  ncc: number;
  ms: number;
  method: string;
}

export type WorkerStatus =
  | { type: 'ready'; count: number }
  | { type: 'progress'; stage: string }
  | { type: 'error'; message: string }
  | { type: 'result'; requestId: number; result: MatchResult };
