#include "plugin.hpp"
#include <algorithm>
#include <cstdint>
#include <array>
#include <cmath>
#include <random>
#include <string>
#include <vector>

static const std::vector<std::string>& msqScaleNames() {
	static const std::vector<std::string> names = {
		"Chromatic", "Major", "Minor", "Pentatonic Minor", "Pentatonic Major",
		"Dorian", "Mixolydian", "Phrygian", "Lydian", "Harmonic Minor"
	};
	return names;
}

static std::vector<int> msqScaleIntervals(int scaleIndex) {
	switch (scaleIndex) {
		case 0: return {0,1,2,3,4,5,6,7,8,9,10,11};
		case 1: return {0,2,4,5,7,9,11};
		case 2: return {0,2,3,5,7,8,10};
		case 3: return {0,3,5,7,10};
		case 4: return {0,2,4,7,9};
		case 5: return {0,2,3,5,7,9,10};
		case 6: return {0,2,4,5,7,9,10};
		case 7: return {0,1,3,5,7,8,10};
		case 8: return {0,2,4,6,7,9,11};
		case 9: return {0,2,3,5,7,8,11};
		default: return {0,1,2,3,4,5,6,7,8,9,10,11};
	}
}

static int msqQuantize(int midi, int scaleIndex, int root) {
	midi = clamp(midi, 0, 127);
	auto intervals = msqScaleIntervals(scaleIndex);
	if (intervals.empty()) return midi;
	int best = midi;
	int bestDist = 999;
	for (int octave = -1; octave <= 10; octave++) {
		for (int iv : intervals) {
			int cand = octave * 12 + root + iv;
			if (cand < 0 || cand > 127) continue;
			int dist = std::abs(cand - midi);
			if (dist < bestDist) { bestDist = dist; best = cand; }
		}
	}
	return best;
}

static std::vector<bool> msqEuclidean(int steps, int fills, int rotation) {
	std::vector<bool> pattern(steps, false);
	if (steps <= 0) return pattern;
	fills = clamp(fills, 0, steps);
	if (fills == 0) return pattern;
	if (fills >= steps) { std::fill(pattern.begin(), pattern.end(), true); return pattern; }
	// Bjorklund-like simple bucket method
	int bucket = 0;
	for (int i = 0; i < steps; i++) {
		bucket += fills;
		if (bucket >= steps) {
			bucket -= steps;
			int idx = (i + rotation) % steps;
			pattern[idx] = true;
		}
	}
	// rotate pattern by rotation for consistency
	return pattern;
}

static int msqPingpong(long k, int n) {
	if (n <= 1) return 0;
	long period = 2L * n - 2;
	long pp = ((k % period) + period) % period;
	return (int) (pp < n ? pp : period - pp);
}
static int msqSide(long k, int n) {
	if (n <= 1) return 0;
	long kk = ((k % n) + n) % n;
	long pp = kk / 2;
	return (kk % 2 == 0) ? (int) pp : n - 1 - (int) pp;
}

struct MSQRootParamQuantity : ParamQuantity {
	std::string getDisplayValueString() override {
		static const char* names[12] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
		int v = clamp((int)std::round(getValue()), 0, 11);
		return names[v];
	}
};

struct MSQ : Module {
	enum ParamId {
		CLOCK_SOURCE_PARAM, // 0=Internal,1=External
		BPM_PARAM,
		RUN_PARAM,
		RESET_PARAM,
		LENGTH_PARAM,
		DENSITY_PARAM,
		PROBABILITY_PARAM,
		ROOT_PARAM,
		SCALE_PARAM,
		OCTAVE_MIN_PARAM,
		OCTAVE_MAX_PARAM,
		GATE_LENGTH_PARAM,
		SWING_PARAM,
		DIRECTION_PARAM, // 0=Forward,1=Reverse,2=PingPong,3=Random
		GENERATE_PARAM,
		MUTATE_PARAM,
		CLEAR_PARAM,
		PATTERN_LOCK_PARAM,
		PATTERN_SHIFT_PARAM,
		PATTERN_SHIFT_BARS_PARAM,
		TRANSPOSE_PARAM,
		TRANSPOSE_UNIT_PARAM,
		RHYTHM_MODE_PARAM,
		FILLS_PARAM,
		CHANCE_PARAM,
		DEVELOPMENT_PARAM,
		AB_CHANCE_PARAM,
		// Transform System (appended 2026-12-12, ids at end only)
		TRANSFORM_PARAM,
		TRANSFORM_AMOUNT_PARAM,
		TRANSFORM_AUTO_APPLY_PARAM,
		TRANSFORM_APPLY_PARAM,
		TRANSFORM_SEC1_PARAM,
		TRANSFORM_SEC2_PARAM,
		TRANSFORM_SEC3_PARAM,
		// Note Length Scale (appended 2026-12-15 amendment, id at end only)
		NOTE_LENGTH_SCALE_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		CLOCK_INPUT,
		RESET_INPUT,
		RUN_INPUT,
		DENSITY_CV_INPUT,
		PROBABILITY_CV_INPUT,
		TRANSFORM_TRIGGER_INPUT,
		INPUTS_LEN
	};
	enum OutputId {
		PITCH_OUTPUT,
		GATE_OUTPUT,
		VELOCITY_OUTPUT,
		EOC_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		RUN_LIGHT,
		STEP_LIGHT,
		LIGHTS_LEN
	};

	struct Step {
		bool gate = false;
		int note = 60;
		float velocity = 0.8f;
		float probability = 1.f;
		// Transform System extensions (additive; defaults = no transform)
		float gateLengthOverride = -1.f;
		float warpOffset = 0.f;
		uint8_t chopParts = 0;
		uint8_t chopGapMask = 0;
		float chopVariation = 0.f;
		float glideTime = 0.f;
		uint8_t arpCount = 0;
		int arpPitches[4] = {0, 0, 0, 0};
	};

	std::array<Step, 64> steps{};
	std::array<Step, 64> stepsB{};
	bool usePatternB = false;
	int playIndex = 0;
	bool pingForward = true;
	double phase = 0.0;
	int gateSamplesRemaining = 0;
	bool noteLengthOverrun = false; // context-menu setting: false = clamp to step, true = overrun into rests
	int shiftBarCounter = 0;
	int pendingGenerate = 0; // 1=generate,2=mutate,3=clear
	float lastStepSeconds = 0.125f;
	double samplesSinceLastStep = 0.0;
	int lastClockSource = -1;
	int pendingStepTrigger = 0;
	int swingStepCount = 0;
	std::array<bool, 64> turingBits{};
	dsp::SchmittTrigger clockTrigger;
	dsp::SchmittTrigger resetTrigger;
	dsp::SchmittTrigger resetButtonTrigger;
	dsp::SchmittTrigger generateTrigger;
	dsp::SchmittTrigger mutateTrigger;
	dsp::SchmittTrigger clearTrigger;
	dsp::PulseGenerator eocPulse;
	dsp::PulseGenerator stepPulse;
	std::mt19937 rng{std::random_device{}()};

	// ---- Transform System ----
	enum TfKind { TF_RECOMBINE = 0, TF_CHOP, TF_CONNECT, TF_SPAN, TF_WARP, TF_QUANTIZE, TF_GLISSANDO, TF_ARPEGGIO, TF_KIND_LEN };
	struct TfSettings { float sec[3] = {0.f, 0.f, 0.f}; };
	std::array<TfSettings, TF_KIND_LEN> tfSettings{};
	int lastTransform = -1;
	std::array<Step, 64> tfUndoSteps{};
	bool hasTfUndo = false;
	dsp::SchmittTrigger tfApplyTrig, tfTriggerTrig;
	// Sub-step playback state (Chop / Arpeggio)
	bool subActive = false;
	bool subIsArp = false;
	int subIdx = 0;
	int subTotal = 0;
	int subTimer = 0;
	int subDurSamples = 0;
	int subPitches[4] = {0, 0, 0, 0};
	int subBaseMidi = 60;
	uint8_t subChopMask = 0;
	float subChopVar = 0.f;
	float subGateLen = 0.5f;
	int subMidi = 60;
	// Glissando state
	float lastPitchVolts = 0.f;
	float glideFromV = 0.f;
	float glideToV = 0.f;
	int glideTimer = 0;
	int glideDurSamples = 0;

	struct FocusedQuantity : ParamQuantity {
		int slot = 0;
		std::string getDisplayValueString() override {
			auto* m = dynamic_cast<MSQ*>(module);
			if (!m) return "0";
			return m->focusedDisplay(slot, getValue());
		}
		void setDisplayValueString(std::string s) override {
			bool ok = false;
			float v = 0.f;
			const char* c = s.c_str();
			while (*c && !((*c >= '0' && *c <= '9') || *c == '-' || *c == '+')) c++;
			if (*c) { char* end = nullptr; v = std::strtof(c, &end); ok = end != c && std::isfinite(v); }
			if (ok) setValue(utClampfT(v, 0.f, 15.f));
		}
		static float utClampfT(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
	};

	float rnd01() { return std::uniform_real_distribution<float>(0.f, 1.f)(rng); }
	bool lockedNow() { return params[PATTERN_LOCK_PARAM].getValue() > 0.5f; }
	int tfIndex() { return clamp((int) std::round(params[TRANSFORM_PARAM].getValue()), 0, TF_KIND_LEN - 1); }
	float tfAmount() { return clamp(params[TRANSFORM_AMOUNT_PARAM].getValue(), 0.f, 1.f); }
	float secFrac(int slot) { return clamp(params[TRANSFORM_SEC1_PARAM + slot].getValue() / 15.f, 0.f, 1.f); }
	int secIndex(int slot, int maxOpt) {
		return clamp((int) std::round(params[TRANSFORM_SEC1_PARAM + slot].getValue()), 0, std::max(0, maxOpt - 1));
	}
	int tfSecRole(int tf, int slot) {
		switch (tf) {
			case TF_RECOMBINE: return slot == 2 ? 2 : 0;
			case TF_CHOP: return slot == 2 ? 1 : 0;
			case TF_CONNECT: return 1;
			case TF_SPAN: return slot == 0 ? 0 : 3;
			case TF_WARP: return slot == 0 ? 0 : 3;
			case TF_QUANTIZE: return slot == 0 ? 0 : 3;
			case TF_GLISSANDO: return slot == 0 ? 1 : 3;
			case TF_ARPEGGIO: return slot == 2 ? 2 : 0;
			default: return 3;
		}
	}
	std::string tfSecOption(int tf, int slot, int idx) {
		switch (tf) {
			case TF_RECOMBINE:
				if (slot == 0) { static const char* o[4] = {"Pitch", "Rhythm", "Velocity", "Gate Length"}; return o[clamp(idx, 0, 3)]; }
				{ static const char* o[3] = {"Shuffle", "Mirror", "Rotate"}; return o[clamp(idx, 0, 2)]; }
			case TF_CHOP:
				if (slot == 0) return std::to_string(idx + 2) + " per note";
				{ static const char* o[3] = {"No gaps", "Drop every 2nd", "Drop every 3rd"}; return o[clamp(idx, 0, 2)]; }
			case TF_SPAN: { static const char* o[3] = {"Legato", "Tenuto", "Staccato"}; return o[clamp(idx, 0, 2)]; }
			case TF_WARP: { static const char* o[4] = {"Accelerando", "Ritardando", "S-Curve", "U-Curve"}; return o[clamp(idx, 0, 3)]; }
			case TF_QUANTIZE: { static const char* o[4] = {"Quarter", "Eighth", "Sixteenth", "Sixteenth Triplet"}; return o[clamp(idx, 0, 3)]; }
			case TF_ARPEGGIO:
				if (slot == 0) { static const char* o[8] = {"Up", "Down", "Up-Down", "Down-Up", "Random", "Forward", "Backward", "Side to Side"}; return o[clamp(idx, 0, 7)]; }
				return std::to_string(idx + 2) + " per note";
			default: return "";
		}
	}
	int tfSecOptionCount(int tf, int slot) {
		switch (tf) {
			case TF_RECOMBINE: return slot == 0 ? 4 : 3;
			case TF_CHOP: return 3;
			case TF_SPAN: return 3;
			case TF_WARP: return 4;
			case TF_QUANTIZE: return 4;
			case TF_ARPEGGIO: return slot == 0 ? 8 : 3;
			default: return 0;
		}
	}
	std::string focusedDisplay(int slot, float v) {
		int tf = tfIndex();
		int role = tfSecRole(tf, slot);
		if (role == 3) return "Not used";
		if (role == 1) return string::f("%d%%", (int) std::round(clamp(v / 15.f, 0.f, 1.f) * 100.f));
		if (role == 2) return string::f("%d", clamp((int) std::round(v), 0, 15));
		int idx = clamp((int) std::round(v), 0, std::max(0, tfSecOptionCount(tf, slot) - 1));
		return tfSecOption(tf, slot, idx);
	}
	void tfSyncSecondaries() {
		int tf = tfIndex();
		if (tf == lastTransform) return;
		if (lastTransform >= 0 && lastTransform < TF_KIND_LEN) {
			for (int s = 0; s < 3; s++)
				tfSettings[(size_t) lastTransform].sec[s] = params[TRANSFORM_SEC1_PARAM + s].getValue();
		}
		for (int s = 0; s < 3; s++)
			params[TRANSFORM_SEC1_PARAM + s].setValue(tfSettings[(size_t) tf].sec[s]);
		lastTransform = tf;
	}
	void saveTfUndo() {
		tfUndoSteps = steps;
		hasTfUndo = true;
	}
	void undoTransform() {
		if (!hasTfUndo || lockedNow()) return;
		steps = tfUndoSteps;
		hasTfUndo = false;
		subActive = false;
		glideTimer = 0;
	}

	template <typename T>
	void tfPermute(std::vector<T>& vals, int mode, int rotSteps, float amount) {
		int n = (int) vals.size();
		if (n <= 1) return;
		std::vector<int> part;
		for (int i = 0; i < n; i++) if (rnd01() < amount) part.push_back(i);
		if ((int) part.size() <= 1) return;
		std::vector<T> sub;
		for (int i : part) sub.push_back(vals[(size_t) i]);
		if (mode == 0) {
			for (int i = (int) sub.size() - 1; i > 0; i--) {
				std::uniform_int_distribution<int> d(0, i);
				std::swap(sub[(size_t) i], sub[(size_t) d(rng)]);
			}
		} else if (mode == 1) {
			std::reverse(sub.begin(), sub.end());
		} else {
			int r = ((rotSteps % (int) sub.size()) + (int) sub.size()) % (int) sub.size();
			std::rotate(sub.begin(), sub.begin() + r, sub.end());
		}
		for (size_t k = 0; k < part.size(); k++) vals[(size_t) part[k]] = sub[k];
	}

	int scaleDegreeSeq(const std::vector<int>& intervals, int k) const {
		int dc = std::max(1, (int) intervals.size());
		int oct = k >= 0 ? k / dc : -((-k + dc - 1) / dc);
		int idx = ((k % dc) + dc) % dc;
		return oct * 12 + intervals[(size_t) idx];
	}
	int arpWalkIndex(int shape, long j, int window) {
		if (window <= 1) return 0;
		switch (shape) {
			case 1: case 6: return window - 1 - (int) (j % window);
			case 2: return msqPingpong(j, window);
			case 3: return window - 1 - msqPingpong(j, window);
			case 4: { std::uniform_int_distribution<int> d(0, window - 1); return d(rng); }
			case 7: return msqSide(j, window);
			default: return (int) (j % window);
		}
	}

	void applyTransform() {
		if (lockedNow()) return;
		saveTfUndo();
		int len = clampLength();
		int tf = tfIndex();
		float amount = tfAmount();
		switch (tf) {
			case TF_RECOMBINE: {
				int dim = secIndex(0, 4);
				int mode = secIndex(1, 3);
				int rot = secIndex(2, 16);
				if (dim == 0) {
					std::vector<int> vals((size_t) len);
					for (int i = 0; i < len; i++) vals[(size_t) i] = steps[i].note;
					tfPermute(vals, mode, rot, amount);
					for (int i = 0; i < len; i++) steps[i].note = clamp(vals[(size_t) i], 0, 127);
				} else if (dim == 1) {
					std::vector<float> vals((size_t) len);
					for (int i = 0; i < len; i++) vals[(size_t) i] = steps[i].gate ? 1.f : 0.f;
					tfPermute(vals, mode, rot, amount);
					for (int i = 0; i < len; i++) steps[i].gate = vals[(size_t) i] > 0.5f;
				} else if (dim == 2) {
					std::vector<float> vals((size_t) len);
					for (int i = 0; i < len; i++) vals[(size_t) i] = steps[i].velocity;
					tfPermute(vals, mode, rot, amount);
					for (int i = 0; i < len; i++) steps[i].velocity = clamp(vals[(size_t) i], 0.f, 1.f);
				} else {
					std::vector<float> vals((size_t) len);
					for (int i = 0; i < len; i++) vals[(size_t) i] = steps[i].gateLengthOverride;
					tfPermute(vals, mode, rot, amount);
					for (int i = 0; i < len; i++) steps[i].gateLengthOverride = vals[(size_t) i];
				}
				break;
			}
			case TF_CHOP: {
				int parts = 2 + secIndex(0, 3);
				int gapMode = secIndex(1, 3);
				float variation = secFrac(2);
				uint8_t mask = 0;
				if (gapMode == 1) mask = 0xAA;
				else if (gapMode == 2) mask = 0x24;
				for (int i = 0; i < len; i++) {
					Step& s = steps[i];
					if (!s.gate) continue;
					if (rnd01() >= amount) continue;
					s.chopParts = (uint8_t) parts;
					s.chopGapMask = mask;
					s.chopVariation = variation;
				}
				break;
			}
			case TF_CONNECT: {
				float density = secFrac(0);
				float spreadSemis = secFrac(1) * 12.f;
				float tieChance = secFrac(2);
				int root = (int) std::round(params[ROOT_PARAM].getValue());
				int scale = (int) std::round(params[SCALE_PARAM].getValue());
				for (int segStart = 0; segStart < len; ) {
					int a = segStart;
					while (a < len && !steps[a].gate) a++;
					if (a >= len) break;
					int b = a + 1;
					while (b < len && !steps[b].gate) b++;
					if (b >= len) break;
					for (int i = a + 1; i < b; i++) {
						if (rnd01() >= density * amount) continue;
						float tt = (float) (i - a) / (float) (b - a);
						float target = steps[a].note + (float) (steps[b].note - steps[a].note) * tt;
						target += (rnd01() - 0.5f) * 2.f * spreadSemis;
						Step& s = steps[i];
						s.note = msqQuantize((int) std::round(target), scale, root);
						s.gate = true;
						s.velocity = clamp(steps[a].velocity + (steps[b].velocity - steps[a].velocity) * tt, 0.08f, 1.f);
						if (rnd01() < tieChance) s.gateLengthOverride = 1.f;
					}
					segStart = b;
				}
				break;
			}
			case TF_SPAN: {
				int artic = secIndex(0, 3);
				float target = artic == 0 ? 1.f : (artic == 1 ? 0.85f : 0.2f);
				float globalGL = clamp(params[GATE_LENGTH_PARAM].getValue(), 1.f, 100.f) / 100.f;
				for (int i = 0; i < len; i++) {
					Step& s = steps[i];
					float cur = s.gateLengthOverride >= 0.f ? s.gateLengthOverride : globalGL;
					s.gateLengthOverride = clamp(cur + (target - cur) * amount, 0.02f, 1.f);
				}
				break;
			}
			case TF_WARP: {
				int curve = secIndex(0, 4);
				const float pi = 3.14159265f;
				for (int i = 0; i < len; i++) {
					float tt = (float) (i % 16) / 15.f;
					float c = 0.f;
					switch (curve) {
						case 0: c = 1.f - tt; break;
						case 1: c = tt; break;
						case 2: c = std::sin(tt * pi); break;
						default: c = 1.f - std::sin(tt * pi); break;
					}
					steps[i].warpOffset = clamp(c * 0.45f * amount, 0.f, 0.5f);
				}
				break;
			}
			case TF_QUANTIZE: {
				int gridSel = secIndex(0, 4);
				int gridSteps = gridSel == 0 ? 4 : (gridSel == 1 ? 8 : (gridSel == 2 ? 16 : 24));
				float keep = 1.f - amount;
				for (int i = 0; i < len; i++) {
					Step& s = steps[i];
					s.warpOffset *= keep;
					s.chopVariation *= keep;
					int per = std::max(1, 16 / std::max(1, gridSteps));
					if (gridSteps >= 16 && (i % 16) % per == 0 && amount >= 0.999f) s.warpOffset = 0.f;
				}
				break;
			}
			case TF_GLISSANDO: {
				float glide = secFrac(0) * amount;
				for (int i = 0; i < len; i++) steps[i].glideTime = glide;
				break;
			}
			case TF_ARPEGGIO: {
				int shape = secIndex(0, 8);
				int perNote = 2 + secIndex(1, 3);
				int rangeDeg = secIndex(2, 16);
				int window = rangeDeg + 1;
				int root = (int) std::round(params[ROOT_PARAM].getValue());
				int scale = (int) std::round(params[SCALE_PARAM].getValue());
				auto intervals = msqScaleIntervals(scale);
				for (int i = 0; i < len; i++) {
					Step& s = steps[i];
					if (!s.gate) continue;
					if (rnd01() >= amount) continue;
					int baseIdx = 0;
					int best = 9999;
					for (int k = -30; k <= 90; k++) {
						int cand = root + scaleDegreeSeq(intervals, k);
						int dist = std::abs(cand - s.note);
						if (dist < best) { best = dist; baseIdx = k; }
					}
					s.arpCount = (uint8_t) perNote;
					for (int j = 0; j < perNote && j < 4; j++) {
						int wi = arpWalkIndex(shape, j, window);
						s.arpPitches[j] = clamp(root + scaleDegreeSeq(intervals, baseIdx + wi), 0, 127);
					}
				}
				break;
			}
			default: break;
		}
	}

	MSQ() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configSwitch(CLOCK_SOURCE_PARAM, 0.f, 1.f, 0.f, "Clock Source", {"Internal", "External"});
		configParam(BPM_PARAM, 30.f, 300.f, 120.f, "BPM");
		configSwitch(RUN_PARAM, 0.f, 1.f, 1.f, "Run", {"Off", "On"});
		configButton(RESET_PARAM, "Reset");
		configParam(LENGTH_PARAM, 1.f, 64.f, 16.f, "Length");
		paramQuantities[LENGTH_PARAM]->snapEnabled = true;
		configParam(DENSITY_PARAM, 0.f, 100.f, 60.f, "Density", "%");
		paramQuantities[DENSITY_PARAM]->snapEnabled = true;
		configParam(PROBABILITY_PARAM, 0.f, 100.f, 100.f, "Step Probability", "%");
		paramQuantities[PROBABILITY_PARAM]->snapEnabled = true;
		configParam<MSQRootParamQuantity>(ROOT_PARAM, 0.f, 11.f, 0.f, "Root");
		paramQuantities[ROOT_PARAM]->snapEnabled = true;
		configSwitch(SCALE_PARAM, 0.f, 9.f, 1.f, "Scale", {"Chromatic","Major","Minor","Pentatonic Minor","Pentatonic Major","Dorian","Mixolydian","Phrygian","Lydian","Harmonic Minor"});
		configParam(OCTAVE_MIN_PARAM, 1.f, 7.f, 3.f, "Octave Min");
		paramQuantities[OCTAVE_MIN_PARAM]->snapEnabled = true;
		configParam(OCTAVE_MAX_PARAM, 1.f, 7.f, 5.f, "Octave Max");
		paramQuantities[OCTAVE_MAX_PARAM]->snapEnabled = true;
		configParam(GATE_LENGTH_PARAM, 1.f, 100.f, 50.f, "Gate Length", "%");
		paramQuantities[GATE_LENGTH_PARAM]->snapEnabled = true;
		configParam(NOTE_LENGTH_SCALE_PARAM, 10.f, 200.f, 100.f, "Note Length Scale", "%");
		paramQuantities[NOTE_LENGTH_SCALE_PARAM]->snapEnabled = true;
		configParam(SWING_PARAM, 0.f, 100.f, 0.f, "Swing", "%");
		paramQuantities[SWING_PARAM]->snapEnabled = true;
		configSwitch(DIRECTION_PARAM, 0.f, 3.f, 0.f, "Direction", {"Forward","Reverse","Ping-Pong","Random"});
		configButton(GENERATE_PARAM, "Generate Pattern");
		configButton(MUTATE_PARAM, "Mutate Pattern");
		configButton(CLEAR_PARAM, "Clear Pattern");
		configSwitch(PATTERN_LOCK_PARAM, 0.f, 1.f, 0.f, "Pattern Lock", {"Off","On"});
		configSwitch(PATTERN_SHIFT_PARAM, 0.f, 1.f, 0.f, "Pattern Shift", {"Off","On"});
		configParam(PATTERN_SHIFT_BARS_PARAM, 1.f, 64.f, 4.f, "Pattern Shift Bars");
		paramQuantities[PATTERN_SHIFT_BARS_PARAM]->snapEnabled = true;
		configParam(TRANSPOSE_PARAM, -24.f, 24.f, 0.f, "Transpose");
		paramQuantities[TRANSPOSE_PARAM]->snapEnabled = true;
		configSwitch(TRANSPOSE_UNIT_PARAM, 0.f, 1.f, 0.f, "Transpose Unit", {"Semitones", "Octaves"});
		configSwitch(RHYTHM_MODE_PARAM, 0.f, 2.f, 0.f, "Rhythm Mode", {"Euclidean", "Random", "Turing"});
		configParam(FILLS_PARAM, 0.f, 64.f, 5.f, "Fills");
		paramQuantities[FILLS_PARAM]->snapEnabled = true;
		configParam(CHANCE_PARAM, 0.f, 100.f, 100.f, "Chance", "%");
		paramQuantities[CHANCE_PARAM]->snapEnabled = true;
		configSwitch(DEVELOPMENT_PARAM, 0.f, 4.f, 0.f, "Development", {"Off", "Evolve Every Bar", "Evolve Every 4 Bars", "Build", "Fill Every 4th Bar"});
		configParam(AB_CHANCE_PARAM, 0.f, 100.f, 0.f, "A/B Chance", "%");
		paramQuantities[AB_CHANCE_PARAM]->snapEnabled = true;
		configSwitch(TRANSFORM_PARAM, 0.f, 7.f, 0.f, "Transform", {"Recombine", "Chop", "Connect", "Span", "Time Warp", "Quantize", "Glissando", "Arpeggio"});
		configParam(TRANSFORM_AMOUNT_PARAM, 0.f, 1.f, 1.f, "Transform Amount", " %", 0.f, 100.f);
		configSwitch(TRANSFORM_AUTO_APPLY_PARAM, 0.f, 1.f, 0.f, "Transform Auto-Apply", {"Off", "On"});
		configButton(TRANSFORM_APPLY_PARAM, "Apply transformation");
		configParam<FocusedQuantity>(TRANSFORM_SEC1_PARAM, 0.f, 15.f, 0.f, "Transform option 1");
		configParam<FocusedQuantity>(TRANSFORM_SEC2_PARAM, 0.f, 15.f, 0.f, "Transform option 2");
		configParam<FocusedQuantity>(TRANSFORM_SEC3_PARAM, 0.f, 15.f, 1.f, "Transform option 3");
		for (int s = 0; s < 3; s++) {
			getParamQuantity(TRANSFORM_SEC1_PARAM + s)->snapEnabled = true;
			dynamic_cast<FocusedQuantity*>(getParamQuantity(TRANSFORM_SEC1_PARAM + s))->slot = s;
		}
		auto setTf = [this](int k, float a, float b, float c) {
			tfSettings[(size_t) k].sec[0] = a;
			tfSettings[(size_t) k].sec[1] = b;
			tfSettings[(size_t) k].sec[2] = c;
		};
		setTf(TF_RECOMBINE, 0.f, 0.f, 1.f);
		setTf(TF_CHOP, 0.f, 0.f, 0.f);
		setTf(TF_CONNECT, 8.f, 8.f, 8.f);
		setTf(TF_SPAN, 0.f, 0.f, 0.f);
		setTf(TF_WARP, 0.f, 0.f, 0.f);
		setTf(TF_QUANTIZE, 2.f, 0.f, 0.f);
		setTf(TF_GLISSANDO, 8.f, 0.f, 0.f);
		setTf(TF_ARPEGGIO, 0.f, 0.f, 7.f);
		lastTransform = TF_RECOMBINE;

		configInput(CLOCK_INPUT, "Clock");
		configInput(RESET_INPUT, "Reset");
		configInput(RUN_INPUT, "Run");
		configInput(DENSITY_CV_INPUT, "Density CV");
		configInput(PROBABILITY_CV_INPUT, "Probability CV");
		configInput(TRANSFORM_TRIGGER_INPUT, "Transform trigger");
		configOutput(PITCH_OUTPUT, "Pitch 1V/Oct");
		configOutput(GATE_OUTPUT, "Gate");
		configOutput(VELOCITY_OUTPUT, "Velocity");
		configOutput(EOC_OUTPUT, "End of Cycle");

		generatePattern();
	}

	void onReset() override {
		doReset();
		for (auto& s : steps) s = Step();
		for (auto& s : stepsB) s = Step();
		usePatternB = false;
		shiftBarCounter = 0;
		hasTfUndo = false;
		lastTransform = 0;
		subActive = false;
		glideTimer = 0;
	}

	void onRandomize() override {
		if (params[PATTERN_LOCK_PARAM].getValue() > 0.5f) return;
		generatePattern();
	}

	int clampLength() {
		return clamp((int)std::round(params[LENGTH_PARAM].getValue()), 1, 64);
	}

	float densityValue() {
		float d = params[DENSITY_PARAM].getValue();
		if (inputs[DENSITY_CV_INPUT].isConnected())
			d += inputs[DENSITY_CV_INPUT].getVoltage() * 10.f;
		return clamp(d, 0.f, 100.f);
	}

	float probabilityValue() {
		float p = params[PROBABILITY_PARAM].getValue();
		if (inputs[PROBABILITY_CV_INPUT].isConnected())
			p += inputs[PROBABILITY_CV_INPUT].getVoltage() * 10.f;
		return clamp(p, 0.f, 100.f);
	}

	void generatePattern() {
		int len = clampLength();
		int root = (int)std::round(params[ROOT_PARAM].getValue());
		int scale = (int)std::round(params[SCALE_PARAM].getValue());
		int octMin = (int)std::round(params[OCTAVE_MIN_PARAM].getValue());
		int octMax = (int)std::round(params[OCTAVE_MAX_PARAM].getValue());
		if (octMax < octMin) std::swap(octMax, octMin);
		float dens = densityValue() / 100.f;
		int fills = clamp((int)std::round(params[FILLS_PARAM].getValue()), 0, 64);
		int mode = (int)std::round(params[RHYTHM_MODE_PARAM].getValue());
		std::uniform_real_distribution<float> uni(0.f, 1.f);
		std::uniform_int_distribution<int> octDist(octMin, octMax);
		auto intervals = msqScaleIntervals(scale);
		std::uniform_int_distribution<int> degDist(0, std::max(0, (int)intervals.size() - 1));

		std::vector<bool> pattern(len, false);
		if (mode == 0) {
			pattern = msqEuclidean(len, std::min(fills, len), 0);
		} else if (mode == 2) {
			// Turing: seed random register. Density controls change probability during playback.
			for (int i = 0; i < len; i++) pattern[i] = uni(rng) < 0.5f;
		} else {
			for (int i = 0; i < len; i++) pattern[i] = uni(rng) < dens;
		}

		for (int i = 0; i < 64; i++) {
			Step& s = steps[i];
			s.gate = (i < len) ? pattern[i] : false;
			if (i < len) turingBits[i] = pattern[i];
			else turingBits[i] = false;
			int octave = octDist(rng);
			int deg = intervals.empty() ? 0 : intervals[degDist(rng)];
			s.note = clamp(octave * 12 + root + deg, 0, 127);
			s.velocity = 0.55f + uni(rng) * 0.45f;
			s.probability = probabilityValue() / 100.f;
		}
		// Pattern B variation for A/B.
		stepsB = steps;
		std::uniform_real_distribution<float> uniB(0.f, 1.f);
		for (int i = 0; i < clampLength(); i++) {
			if (uniB(rng) < 0.2f) stepsB[i].gate = !stepsB[i].gate;
		}
		shiftBarCounter = 0;
	}

	void mutatePattern() {
		int len = clampLength();
		int root = (int)std::round(params[ROOT_PARAM].getValue());
		int scale = (int)std::round(params[SCALE_PARAM].getValue());
		int octMin = (int)std::round(params[OCTAVE_MIN_PARAM].getValue());
		int octMax = (int)std::round(params[OCTAVE_MAX_PARAM].getValue());
		if (octMax < octMin) std::swap(octMax, octMin);
		float dens = densityValue() / 100.f;
		std::uniform_real_distribution<float> uni(0.f, 1.f);
		std::uniform_int_distribution<int> octDist(octMin, octMax);
		auto intervals = msqScaleIntervals(scale);
		std::uniform_int_distribution<int> degDist(0, (int)intervals.size() - 1);
		for (int i = 0; i < len; i++) {
			if (uni(rng) < 0.25f) {
				Step& s = steps[i];
				if (uni(rng) < 0.5f) s.gate = !s.gate;
				else {
					s.gate = (uni(rng) < dens);
					int octave = octDist(rng);
					int deg = intervals[degDist(rng)];
					s.note = clamp(octave * 12 + root + deg, 0, 127);
					s.velocity = clamp(s.velocity + (uni(rng) - 0.5f) * 0.3f, 0.1f, 1.f);
				}
				s.probability = probabilityValue() / 100.f;
			}
		}
	}

	void clearPattern() {
		for (auto& s : steps) s = Step();
		shiftBarCounter = 0;
	}

	void doReset() {
		playIndex = 0;
		pingForward = true;
		phase = 0.0;
		gateSamplesRemaining = 0;
		eocPulse.reset();
		stepPulse.reset();
		samplesSinceLastStep = 0.0;
		pendingStepTrigger = 0;
		swingStepCount = 0;
	}

	int nextIndex(int len) {
		int dir = (int)std::round(params[DIRECTION_PARAM].getValue());
		if (dir == 1) { // reverse
			int n = playIndex - 1;
			return (n < 0) ? len - 1 : n;
		}
		if (dir == 2) { // pingpong
			if (len <= 1) return 0;
			if (pingForward) {
				if (playIndex >= len - 1) { pingForward = false; return playIndex - 1; }
				return playIndex + 1;
			} else {
				if (playIndex <= 0) { pingForward = true; return 1 < len ? 1 : 0; }
				return playIndex - 1;
			}
		}
		if (dir == 3) { // random
			std::uniform_int_distribution<int> dist(0, len - 1);
			return dist(rng);
		}
		// forward
		int n = playIndex + 1;
		return (n >= len) ? 0 : n;
	}

	int peekNextIndex(int len) {
		int dir = (int) std::round(params[DIRECTION_PARAM].getValue());
		if (dir == 1) return playIndex - 1 < 0 ? len - 1 : playIndex - 1;
		if (dir == 2) {
			if (len <= 1) return 0;
			if (pingForward) return playIndex >= len - 1 ? playIndex - 1 : playIndex + 1;
			return playIndex <= 0 ? (1 < len ? 1 : 0) : playIndex - 1;
		}
		if (dir == 3) return playIndex; // random: no warp prediction
		int n = playIndex + 1;
		return n >= len ? 0 : n;
	}

	void process(const ProcessArgs& args) override {
		tfSyncSecondaries();
		if (tfApplyTrig.process(params[TRANSFORM_APPLY_PARAM].getValue())) applyTransform();
		if (tfTriggerTrig.process(inputs[TRANSFORM_TRIGGER_INPUT].getVoltage())) applyTransform();
		if (generateTrigger.process(params[GENERATE_PARAM].getValue())) pendingGenerate = 1;
		if (mutateTrigger.process(params[MUTATE_PARAM].getValue())) pendingGenerate = 2;
		if (clearTrigger.process(params[CLEAR_PARAM].getValue())) pendingGenerate = 3;
		if (pendingGenerate != 0) {
			bool locked = params[PATTERN_LOCK_PARAM].getValue() > 0.5f;
			if (pendingGenerate == 1 && !locked) generatePattern();
			else if (pendingGenerate == 2 && !locked) mutatePattern();
			else if (pendingGenerate == 3 && !locked) clearPattern();
			pendingGenerate = 0;
		}

		bool run = params[RUN_PARAM].getValue() > 0.5f;
		if (inputs[RUN_INPUT].isConnected()) run = inputs[RUN_INPUT].getVoltage() >= 1.f;
		lights[RUN_LIGHT].setBrightness(run ? 1.f : 0.f);

		bool resetInputTriggered = resetTrigger.process(inputs[RESET_INPUT].getVoltage());
		bool doResetNow = resetButtonTrigger.process(params[RESET_PARAM].getValue());
		if (inputs[RESET_INPUT].isConnected()) doResetNow = doResetNow || resetInputTriggered;
		if (doResetNow) doReset();

		int len = clampLength();
		int clockSource = (int)std::round(params[CLOCK_SOURCE_PARAM].getValue());
		if (clockSource != lastClockSource) {
			phase = 0.0;
			samplesSinceLastStep = 0.0;
			pendingStepTrigger = 0;
			lastClockSource = clockSource;
		}
		float bpm = clamp(params[BPM_PARAM].getValue(), 30.f, 300.f);
		float fallbackStepSeconds = 60.f / bpm / 4.f;
		bool extClockEdge = clockTrigger.process(inputs[CLOCK_INPUT].getVoltage());
		bool stepNow = false;
		if (run) {
			if (clockSource == 0) {
				double hz = (double)bpm / 60.0 * 4.0; // 16th notes
				phase += hz * args.sampleTime;
				if (phase >= 1.0) { phase -= 1.0; stepNow = true; }
			} else {
				if (extClockEdge) stepNow = true;
			}
		} else {
			phase = 0.0;
			pendingStepTrigger = 0;
			samplesSinceLastStep = 0.0;
			gateSamplesRemaining = 0;
			subActive = false;
			glideTimer = 0;
		}

		samplesSinceLastStep += 1.0;
		auto fireStep = [&]() {
			int prev = playIndex;
			playIndex = nextIndex(len);
			// End of cycle when wrapping to start in forward/randomish contexts
			if ((playIndex == 0 && prev != 0) || (len == 1)) {
				eocPulse.trigger(0.001f);
				float abChance = clamp(params[AB_CHANCE_PARAM].getValue(), 0.f, 100.f) / 100.f;
				std::uniform_real_distribution<float> uniAB(0.f, 1.f);
				usePatternB = (abChance > 0.f) && (uniAB(rng) < abChance);
			}
			// Pattern shift / development: count 16-step bars.
			bool shiftEnabled = params[PATTERN_SHIFT_PARAM].getValue() > 0.5f;
			bool locked = params[PATTERN_LOCK_PARAM].getValue() > 0.5f;
			if (!locked) {
				shiftBarCounter++;
				int bars = clamp((int)std::round(params[PATTERN_SHIFT_BARS_PARAM].getValue()), 1, 64);
				int threshold = bars * 16;
				int dev = (int)std::round(params[DEVELOPMENT_PARAM].getValue());
				bool isBarBoundary = (shiftBarCounter % 16) == 0;
				int barNumber = shiftBarCounter / 16;
				if (dev == 1 && isBarBoundary) { mutatePattern(); }
				else if (dev == 2 && isBarBoundary && (barNumber % 4) == 0) { mutatePattern(); }
				else if (dev == 3 && isBarBoundary) {
					std::uniform_real_distribution<float> uniD(0.f, 1.f);
					int lenNow = clampLength();
					for (int i = 0; i < lenNow; i++) if (!steps[i].gate && uniD(rng) < 0.08f) steps[i].gate = true;
				}
				else if (dev == 4 && isBarBoundary && (barNumber % 4) == 0) { mutatePattern(); mutatePattern(); }
				if (shiftEnabled && shiftBarCounter >= threshold) {
					shiftBarCounter = 0;
					generatePattern();
				}
				if (params[TRANSFORM_AUTO_APPLY_PARAM].getValue() > 0.5f)
					applyTransform();
			}
			stepPulse.trigger(0.001f);

			int idx = clamp(playIndex, 0, 63);
			const auto& srcSteps = usePatternB ? stepsB : steps;
			Step s = srcSteps[idx];
			float prob = clamp(s.probability * (probabilityValue() / 100.f), 0.f, 1.f);
			std::uniform_real_distribution<float> uni(0.f, 1.f);
			int mode = (int)std::round(params[RHYTHM_MODE_PARAM].getValue());
			bool gate = s.gate;
			if (mode == 2) {
				// Classic Turing-style behavior: read bit, then maybe flip for next loop.
				// Density 0 = locked, 100 = fully random flips.
				float dens = densityValue() / 100.f;
				gate = turingBits[idx];
				if (uni(rng) < dens) turingBits[idx] = !turingBits[idx];
				steps[idx].gate = turingBits[idx];
				// Also evolve pitch occasionally for a Turing-machine melody feel.
				if (uni(rng) < dens * 0.25f) {
					int root = (int)std::round(params[ROOT_PARAM].getValue());
					int scale = (int)std::round(params[SCALE_PARAM].getValue());
					int octMin = (int)std::round(params[OCTAVE_MIN_PARAM].getValue());
					int octMax = (int)std::round(params[OCTAVE_MAX_PARAM].getValue());
					if (octMax < octMin) std::swap(octMax, octMin);
					std::uniform_int_distribution<int> octDist(octMin, octMax);
					auto intervals = msqScaleIntervals(scale);
					if (!intervals.empty()) {
						std::uniform_int_distribution<int> degDist(0, (int)intervals.size() - 1);
						steps[idx].note = clamp(octDist(rng) * 12 + root + intervals[degDist(rng)], 0, 127);
					}
				}
				s = steps[idx];
			}
			float chance = clamp(params[CHANCE_PARAM].getValue(), 0.f, 100.f) / 100.f;
			bool fire = gate && (uni(rng) < prob) && (uni(rng) < chance);
			{
				// Glissando setup for this step (committed glideTime).
				int groot = (int)std::round(params[ROOT_PARAM].getValue());
				int gscale = (int)std::round(params[SCALE_PARAM].getValue());
				int gtrans = (int)std::round(params[TRANSPOSE_PARAM].getValue());
				int gunit = (int)std::round(params[TRANSPOSE_UNIT_PARAM].getValue());
				int gsemi = (gunit == 1) ? gtrans * 12 : gtrans;
				int gnote = msqQuantize(s.note + gsemi, gscale, groot);
				glideFromV = lastPitchVolts;
				glideToV = (gnote - 60) / 12.f;
				float gstepSeconds = (clockSource == 0) ? fallbackStepSeconds : lastStepSeconds;
				glideDurSamples = std::max(0, (int) std::round(gstepSeconds * args.sampleRate * clamp(s.glideTime, 0.f, 1.f)));
				glideTimer = glideDurSamples;
			}
			if (fire) {
				float gateLenPct = s.gateLengthOverride >= 0.f ? clamp(s.gateLengthOverride, 0.02f, 1.f)
					: clamp(params[GATE_LENGTH_PARAM].getValue(), 1.f, 100.f) / 100.f;
				// Note Length Scale amendment: multiply effective length
				// (incl. overrides); clamp mode caps at 100% of step,
				// overrun mode may extend past the step (cut at next onset).
				float nlScale = clamp(params[NOTE_LENGTH_SCALE_PARAM].getValue(), 10.f, 200.f) / 100.f;
				float effGatePct = gateLenPct * nlScale;
				if (!noteLengthOverrun) effGatePct = clamp(effGatePct, 0.02f, 1.f);
				else effGatePct = clamp(effGatePct, 0.02f, 2.f);
				float stepSeconds = (clockSource == 0) ? fallbackStepSeconds : lastStepSeconds;
				int total = std::max(1, (int)std::round(stepSeconds * args.sampleRate));
				int subs = s.arpCount > 1 ? s.arpCount : (s.chopParts > 1 ? s.chopParts : 1);
				subActive = subs > 1;
				if (subActive) {
					subIsArp = s.arpCount > 1;
					subTotal = subs;
					subIdx = 0;
					subDurSamples = std::max(1, total / subs);
					subTimer = subDurSamples;
					subBaseMidi = s.note;
					subChopMask = s.chopGapMask;
					subChopVar = s.chopVariation;
					subGateLen = clamp(effGatePct, 0.02f, 1.f);
					for (int j = 0; j < 4; j++) subPitches[j] = s.arpPitches[j];
					subMidi = subIsArp ? s.arpPitches[0] : s.note;
					gateSamplesRemaining = std::max(1, (int) (subDurSamples * subGateLen));
				} else {
					gateSamplesRemaining = std::max(1, (int)std::round(total * effGatePct));
				}
			} else {
				if (!noteLengthOverrun) gateSamplesRemaining = 0;
				subActive = false;
			}
		};

		if (stepNow) {
			float measured = (float)(samplesSinceLastStep / std::max(1.f, args.sampleRate));
			if (measured >= 0.001f && measured <= 10.f) lastStepSeconds = measured;
			else lastStepSeconds = fallbackStepSeconds;
			samplesSinceLastStep = 0.0;
			swingStepCount++;

			float swing = clamp(params[SWING_PARAM].getValue(), 0.f, 100.f) / 100.f;
			int delaySamples = 0;
			if ((swingStepCount % 2) == 0 && swing > 0.f) {
				delaySamples = (int)std::round(lastStepSeconds * 0.33f * swing * args.sampleRate);
			}
			{
				int targetIdx = peekNextIndex(len);
				float warp = steps[clamp(targetIdx, 0, 63)].warpOffset;
				if (warp > 0.f)
					delaySamples += (int) std::round(clamp(warp, 0.f, 1.f) * lastStepSeconds * args.sampleRate);
			}
			pendingStepTrigger = std::max(0, delaySamples);
			if (pendingStepTrigger == 0) {
				fireStep();
			}
		}
		if (pendingStepTrigger > 0) {
			pendingStepTrigger--;
			if (pendingStepTrigger == 0 && run) {
				fireStep();
			}
		}

		if (run && subActive) {
			subTimer--;
			if (subTimer <= 0) {
				subIdx++;
				if (subIdx >= subTotal) {
					subActive = false;
				} else {
					float jit = subIsArp ? 1.f : 1.f + (rnd01() - 0.5f) * 2.f * subChopVar;
					subTimer = std::max(1, (int) (subDurSamples * jit));
					bool dropped = !subIsArp && ((subChopMask >> subIdx) & 1);
					if (!dropped) {
						if (subIsArp) subMidi = subPitches[subIdx];
						gateSamplesRemaining = std::max(1, (int) (subDurSamples * subGateLen));
					} else {
						gateSamplesRemaining = 0;
					}
				}
			}
		}

		// Gate timing
		bool gateOn = run && gateSamplesRemaining > 0;
		if (gateSamplesRemaining > 0) gateSamplesRemaining--;

		const Step& cur = steps[clamp(playIndex, 0, 63)];
		int root = (int)std::round(params[ROOT_PARAM].getValue());
		int scale = (int)std::round(params[SCALE_PARAM].getValue());
		int transpose = (int)std::round(params[TRANSPOSE_PARAM].getValue());
		int transposeUnit = (int)std::round(params[TRANSPOSE_UNIT_PARAM].getValue());
		int transposeSemitones = (transposeUnit == 1) ? transpose * 12 : transpose;
		int baseNote = subActive ? subMidi : cur.note;
		int note = msqQuantize(baseNote + transposeSemitones, scale, root);
		float pitchV = (note - 60) / 12.f;
		if (glideTimer > 0) {
			if (!subActive && glideDurSamples > 0) {
				float gt = 1.f - (float) glideTimer / (float) glideDurSamples;
				pitchV = glideFromV + (glideToV - glideFromV) * gt;
			}
			glideTimer--;
		}
		lastPitchVolts = pitchV;

		outputs[PITCH_OUTPUT].setVoltage(pitchV);
		outputs[GATE_OUTPUT].setVoltage(gateOn ? 10.f : 0.f);
		outputs[VELOCITY_OUTPUT].setVoltage(clamp(cur.velocity, 0.f, 1.f) * 10.f);
		outputs[EOC_OUTPUT].setVoltage(eocPulse.process(args.sampleTime) ? 10.f : 0.f);
		lights[STEP_LIGHT].setBrightness(stepPulse.process(args.sampleTime) ? 1.f : 0.f);
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "playIndex", json_integer(playIndex));
		json_object_set_new(rootJ, "pingForward", json_boolean(pingForward));
		json_object_set_new(rootJ, "shiftBarCounter", json_integer(shiftBarCounter));
		json_object_set_new(rootJ, "noteLengthOverrun", json_boolean(noteLengthOverrun));
		json_t* stepsJ = json_array();
		for (int i = 0; i < 64; i++) {
			json_t* sJ = json_object();
			json_object_set_new(sJ, "gate", json_boolean(steps[i].gate));
			json_object_set_new(sJ, "note", json_integer(steps[i].note));
			json_object_set_new(sJ, "velocity", json_real(steps[i].velocity));
			json_object_set_new(sJ, "probability", json_real(steps[i].probability));
			json_object_set_new(sJ, "gl", json_real(steps[i].gateLengthOverride));
			json_object_set_new(sJ, "warp", json_real(steps[i].warpOffset));
			json_object_set_new(sJ, "chop", json_integer(steps[i].chopParts));
			json_object_set_new(sJ, "chopMask", json_integer(steps[i].chopGapMask));
			json_object_set_new(sJ, "chopVar", json_real(steps[i].chopVariation));
			json_object_set_new(sJ, "glide", json_real(steps[i].glideTime));
			json_object_set_new(sJ, "arpCount", json_integer(steps[i].arpCount));
			json_t* arpJ = json_array();
			for (int j = 0; j < 4; j++) json_array_append_new(arpJ, json_integer(steps[i].arpPitches[j]));
			json_object_set_new(sJ, "arpPitches", arpJ);
			json_array_append_new(stepsJ, sJ);
		}
		json_object_set_new(rootJ, "steps", stepsJ);
		json_t* tfJ = json_object();
		json_t* secJ = json_array();
		for (int k = 0; k < TF_KIND_LEN; k++) {
			json_t* o = json_array();
			for (int s = 0; s < 3; s++) json_array_append_new(o, json_real(tfSettings[(size_t) k].sec[s]));
			json_array_append_new(secJ, o);
		}
		json_object_set_new(tfJ, "sec", secJ);
		json_object_set_new(rootJ, "transform", tfJ);
		return rootJ;
	}

	void dataFromJson(json_t* rootJ) override {
		if (!rootJ) return;
		json_t* pi = json_object_get(rootJ, "playIndex");
		if (pi) playIndex = clamp((int)json_integer_value(pi), 0, 63);
		json_t* pf = json_object_get(rootJ, "pingForward");
		if (pf) pingForward = json_boolean_value(pf);
		json_t* sb = json_object_get(rootJ, "shiftBarCounter");
		if (sb) shiftBarCounter = std::max(0, (int)json_integer_value(sb));
		json_t* nlo = json_object_get(rootJ, "noteLengthOverrun");
		if (nlo) noteLengthOverrun = json_boolean_value(nlo);
		json_t* stepsJ = json_object_get(rootJ, "steps");
		if (stepsJ && json_is_array(stepsJ)) {
			size_t n = std::min((size_t)64, json_array_size(stepsJ));
			for (size_t i = 0; i < n; i++) {
				json_t* sJ = json_array_get(stepsJ, i);
				if (!sJ) continue;
				json_t* g = json_object_get(sJ, "gate"); if (g) steps[i].gate = json_boolean_value(g);
				json_t* no = json_object_get(sJ, "note"); if (no) steps[i].note = clamp((int)json_integer_value(no), 0, 127);
				json_t* v = json_object_get(sJ, "velocity"); if (v) steps[i].velocity = clamp((float)json_number_value(v), 0.f, 1.f);
				json_t* pr = json_object_get(sJ, "probability"); if (pr) steps[i].probability = clamp((float)json_number_value(pr), 0.f, 1.f);
				json_t* gl = json_object_get(sJ, "gl"); if (gl) steps[i].gateLengthOverride = clamp((float)json_number_value(gl), -1.f, 1.f);
				json_t* wp = json_object_get(sJ, "warp"); if (wp) steps[i].warpOffset = clamp((float)json_number_value(wp), -1.f, 1.f);
				json_t* cp = json_object_get(sJ, "chop"); if (cp) steps[i].chopParts = (uint8_t) clamp((int)json_integer_value(cp), 0, 255);
				json_t* cm = json_object_get(sJ, "chopMask"); if (cm) steps[i].chopGapMask = (uint8_t) clamp((int)json_integer_value(cm), 0, 255);
				json_t* cv2 = json_object_get(sJ, "chopVar"); if (cv2) steps[i].chopVariation = clamp((float)json_number_value(cv2), 0.f, 1.f);
				json_t* gd = json_object_get(sJ, "glide"); if (gd) steps[i].glideTime = clamp((float)json_number_value(gd), 0.f, 1.f);
				json_t* ac = json_object_get(sJ, "arpCount"); if (ac) steps[i].arpCount = (uint8_t) clamp((int)json_integer_value(ac), 0, 4);
				json_t* ap = json_object_get(sJ, "arpPitches");
				if (ap && json_is_array(ap)) {
					size_t an = std::min((size_t) 4, json_array_size(ap));
					for (size_t j = 0; j < an; j++) {
						json_t* vv = json_array_get(ap, j);
						if (vv && json_is_integer(vv)) steps[i].arpPitches[j] = clamp((int)json_integer_value(vv), 0, 127);
					}
				}
			}
		}
		json_t* tfJ = json_object_get(rootJ, "transform");
		if (tfJ && json_is_object(tfJ)) {
			json_t* secJ = json_object_get(tfJ, "sec");
			if (secJ && json_is_array(secJ)) {
				size_t kn = std::min((size_t) TF_KIND_LEN, json_array_size(secJ));
				for (size_t k = 0; k < kn; k++) {
					json_t* o = json_array_get(secJ, k);
					if (!o || !json_is_array(o)) continue;
					size_t sn = std::min((size_t) 3, json_array_size(o));
					for (size_t s = 0; s < sn; s++) {
						json_t* v = json_array_get(o, s);
						if (v && json_is_number(v)) tfSettings[k].sec[s] = clamp((float) json_number_value(v), 0.f, 15.f);
					}
				}
			}
		}
		lastTransform = tfIndex();
		for (int s = 0; s < 3; s++)
			params[TRANSFORM_SEC1_PARAM + s].setValue(tfSettings[(size_t) lastTransform].sec[s]);
	}
};

struct MSQWidget : ModuleWidget {
	MSQWidget(MSQ* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/MSQ.svg")));

		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		float x1 = 10.f, x2 = 40.f, x3 = 70.f, x4 = 100.f, x5 = 130.f;

		// Transport / clock
		addParam(createParamCentered<CKSS>(mm2px(Vec(x1, 20)), module, MSQ::CLOCK_SOURCE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x2, 20)), module, MSQ::BPM_PARAM));
		addParam(createParamCentered<CKSS>(mm2px(Vec(x3, 20)), module, MSQ::RUN_PARAM));
		addChild(createLightCentered<MediumLight<RedLight>>(mm2px(Vec(x3 + 6, 20)), module, MSQ::RUN_LIGHT));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(x4, 20)), module, MSQ::RESET_PARAM));

		// Pattern / feel
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x1, 38)), module, MSQ::LENGTH_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x2, 38)), module, MSQ::DENSITY_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x3, 38)), module, MSQ::PROBABILITY_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x4, 38)), module, MSQ::GATE_LENGTH_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x5, 38)), module, MSQ::SWING_PARAM));

		// Pitch / range
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x1, 56)), module, MSQ::ROOT_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x2, 56)), module, MSQ::SCALE_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(x3, 56)), module, MSQ::OCTAVE_MIN_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(x4, 56)), module, MSQ::OCTAVE_MAX_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(x5, 56)), module, MSQ::DIRECTION_PARAM));

		// Transform band (grown panel, 2026-12-12)
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(12.f, 68)), module, MSQ::TRANSFORM_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(32.f, 68)), module, MSQ::TRANSFORM_AMOUNT_PARAM));
		addParam(createParamCentered<CKSS>(mm2px(Vec(52.f, 68)), module, MSQ::TRANSFORM_AUTO_APPLY_PARAM));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(72.f, 68)), module, MSQ::TRANSFORM_APPLY_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(92.f, 68)), module, MSQ::TRANSFORM_SEC1_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(112.f, 68)), module, MSQ::TRANSFORM_SEC2_PARAM));
		addParam(createParamCentered<RoundBlackSnapKnob>(mm2px(Vec(132.f, 68)), module, MSQ::TRANSFORM_SEC3_PARAM));

		// Actions / lock / shift row
		addParam(createParamCentered<VCVButton>(mm2px(Vec(x1, 85)), module, MSQ::GENERATE_PARAM));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(x2, 85)), module, MSQ::MUTATE_PARAM));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(x3, 85)), module, MSQ::CLEAR_PARAM));
		addParam(createParamCentered<CKSS>(mm2px(Vec(x4, 85)), module, MSQ::PATTERN_LOCK_PARAM));
		addParam(createParamCentered<CKSS>(mm2px(Vec(x5, 85)), module, MSQ::PATTERN_SHIFT_PARAM));

		// Chance / development / transpose row
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x1, 93)), module, MSQ::CHANCE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x2, 93)), module, MSQ::DEVELOPMENT_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x3, 93)), module, MSQ::AB_CHANCE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x4, 93)), module, MSQ::TRANSPOSE_PARAM));
		addParam(createParamCentered<CKSS>(mm2px(Vec(x5, 93)), module, MSQ::TRANSPOSE_UNIT_PARAM));

		// Generation row (fills / rhythm / shift bars)
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x1, 101)), module, MSQ::NOTE_LENGTH_SCALE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x3, 101)), module, MSQ::FILLS_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x4, 101)), module, MSQ::RHYTHM_MODE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(x5, 101)), module, MSQ::PATTERN_SHIFT_BARS_PARAM));
		// Inputs
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x1, 107)), module, MSQ::CLOCK_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x2, 107)), module, MSQ::RESET_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x3, 107)), module, MSQ::RUN_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x4, 107)), module, MSQ::DENSITY_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(x5, 107)), module, MSQ::PROBABILITY_CV_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(136.f, 107)), module, MSQ::TRANSFORM_TRIGGER_INPUT));

		// Outputs
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(x1, 123)), module, MSQ::PITCH_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(x2, 123)), module, MSQ::GATE_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(x3, 123)), module, MSQ::VELOCITY_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(x4, 123)), module, MSQ::EOC_OUTPUT));
		addChild(createLightCentered<MediumLight<GreenLight>>(mm2px(Vec(x1, 131)), module, MSQ::STEP_LIGHT));
	}

	void appendContextMenu(Menu* menu) override {
		MSQ* module = dynamic_cast<MSQ*>(this->module);
		if (!module) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuItem("Generate pattern", "", [=]() { if (!module->params[MSQ::PATTERN_LOCK_PARAM].getValue()) module->generatePattern(); }));
		menu->addChild(createMenuItem("Mutate pattern", "", [=]() { if (!module->params[MSQ::PATTERN_LOCK_PARAM].getValue()) module->mutatePattern(); }));
		menu->addChild(createMenuItem("Clear pattern", "", [=]() { if (!module->params[MSQ::PATTERN_LOCK_PARAM].getValue()) module->clearPattern(); }));
		menu->addChild(createMenuItem("Undo last transformation", "", [=]() { module->undoTransform(); }));
		menu->addChild(createMenuItem("Note Length Overrun: Clamp to Step", module->noteLengthOverrun ? "" : "✓", [=]() { module->noteLengthOverrun = false; }));
		menu->addChild(createMenuItem("Note Length Overrun: Overrun into Rests", module->noteLengthOverrun ? "✓" : "", [=]() { module->noteLengthOverrun = true; }));
	}
};

Model* modelMSQ = createModel<MSQ, MSQWidget>("MSQ");
