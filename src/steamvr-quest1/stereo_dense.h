// Dense stereo depth for the Quest 1's tracking cameras, as a direction grid in the device frame (the same shape of
// output as stereo_depth.h, which it is meant to replace). See docs/passthrough.md, "Dense stereo depth".
//
// Per camera pair (a "rig": the bottom pair 0/2, optionally the top pair 1/3):
//   1. 2x2 box downsample of both 640x480 frames, then rectification into a common virtual pinhole pair (160x120 by
//      default, one rotation for both so the epipolar lines are image rows), through maps built once from the factory
//      calibration (the caller supplies the projections);
//   2. semi-global matching (stereo_sgm.h), parabola sub-pixel, uniqueness test, left-right check, speckle removal;
//   3. every valid pixel becomes a 3D point; the points go into a grid of view directions (device frame), each cell
//      keeps a foreground-favouring quantile of its ranges and a confidence.
// Over time (given the head pose) the cells are fused in inverse depth, and unmeasured cells take the floor plane
// when one is supplied, else a membrane between the measured ones.
#pragma once

#include <stdint.h>

#include "membrane.h"

#include <functional>
#include <memory>
#include <vector>

class SgmMatcher;

class StereoDenseRig
{
public:
	StereoDenseRig();
	~StereoDenseRig();
	StereoDenseRig(const StereoDenseRig &) = delete;
	StereoDenseRig &operator=(const StereoDenseRig &) = delete;

	//! device-frame point (x right, y up, -z forward, metres) -> raw pixel of one camera; false if not visible
	using ProjectFn = std::function<bool(const double p_device[3], double &px, double &py)>;

	struct Params
	{
		int rectW = 160, rectH = 60;      //!< rectified image size
		double focal = 50;                //!< rectified pinhole focal length in rectified pixels (along the rows)
		int rowPixels = 2;                //!< a row averages this many pixels: rows are that much taller than columns are wide
		double nearM = 0.12;              //!< closest depth (sets the disparity range), metres along the rectified axis: a forearm held out from below
		                                  //!< is 15 cm from there, and with 25 here its lower half had no distance (2026-12-17)
		double nearestM = 0.13, farthestM = 12; //!< measured nearer or farther than this: not believed
		double aloneM = 0.22;             //!< nor is a piece nearer than this as a whole: a forearm goes on to a wrist, a wrong match does not
		int maxDisparities = 48;          //!< at most this many (multiple of 16): a rig with a longer baseline sees a bit less near
		int speckleMin = 12;              //!< connected pieces (disparity jumps <= 1 px) smaller than this are dropped
		float fitSmall = 10, fitLarge = 14.6f; //!< and those whose mean misfit (SgmMatcher::Run, own) is over this: a tiny piece, one of 200 pixels up
		float alike = 0.6f;               //!< and those where the two pictures' correlation is under this (Alike)
		int guessMin = 24;                //!< and the pieces that the matcher's guesses make with them, smaller than this
		int maxGap = 40;                  //!< a row's gap up to this wide (pixels) is filled in (FillRows),
		int other = 16;                   //!< unless something this many gray levels brighter or darker than its ends is in it
	};

	//! tl/tr: camera centres in the device frame (left = the one with the smaller x); viewDir: where the rectified
	//! frames look (device frame, need not be a unit vector, must not be parallel to the baseline).
	bool Configure(const Params &p, ProjectFn left, ProjectFn right, const double tl[3], const double tr[3], const double viewDir[3],
	               int imageW, int imageH);

	//! Both frames 8-bit gray imageW x imageH with the same stride. Fills Disparity().
	bool Compute(const uint8_t *left, const uint8_t *right, int stride);

	int Width() const { return W_; }
	int Height() const { return H_; }
	int MaxDisparity() const { return D_; }
	//! Q4 disparity (1/16 px) of the left rectified image; 0 = no valid match
	const uint16_t *Disparity() const { return disp_.data(); }
	//! 0..255 per pixel, 0 where Disparity() is 0
	const uint8_t *Confidence() const { return conf_.data(); }
	//! the pictures of the last Compute at half their size (every 2 x 2 pixels' mean)
	const uint8_t *HalfLeft() const { return hl_.data(); }
	const uint8_t *HalfRight() const { return hr_.data(); }
	const uint8_t *RectifiedLeft() const { return rl_.data(); }
	const uint8_t *RectifiedRight() const { return rr_.data(); }

	//! Rectified pixel (continuous, pixel centres at +0.5) and disparity in pixels -> device-frame point
	void Unproject(double x, double y, double disparity, double p_dev[3]) const;
	//! device-frame direction of a rectified pixel (unit vector)
	void Direction(double x, double y, double d_dev[3]) const;
	//! per pixel, the device-frame point at rectified depth Z is Origin() + Z * ray; one set of rays per raw row a pixel averages.
	//! Row by row: the row's x components, then its y, then its z
	const float *Rays(int tap) const { return rays_.data() + (size_t)tap * W_ * H_ * 3; }
	int RowPixels() const { return params_.rowPixels; }
	const float *Origin() const { return origin_; }
	const float *OriginRight() const { return originR_; } //!< the same rays from the right camera
	//! where Disparity() / DisparityRight() has nothing: the matcher's guesses and filled gaps (FillRows), same format
	const uint16_t *HintLeft() const { return hintL_.data(); }
	const uint16_t *HintRight() const { return hintR_.data(); }
	//! what the right camera measures: Disparity() carried into its picture, same format (0 = not seen)
	const uint16_t *DisparityRight() const { return dispR_.data(); }
	//! where a direction (device frame) falls in either camera's rectified picture (continuous, pixel centres at +0.5; no
	//! clamping); false behind it
	bool Rectify(const double d_dev[3], double &x, double &y) const;
	double Baseline() const { return B_; }
	double Focal() const { return params_.focal; }

	struct Stats
	{
		int pixels = 0;        //!< pixels inside both rectified views
		int matched = 0;       //!< valid disparities after all tests
		double msRectify = 0, msMatch = 0, msFilter = 0;
	};
	const Stats &LastStats() const { return stats_; }

private:
	Params params_;
	int W_ = 0, H_ = 0, D_ = 0, rawW_ = 0, rawH_ = 0;
	double B_ = 0, cx_ = 0, cy_ = 0, fx_ = 0, fy_ = 0;
	double ex_[3] = {1, 0, 0}, ey_[3] = {0, 1, 0}, ez_[3] = {0, 0, 1}, tl_[3] = {0, 0, 0}, tr_[3] = {0, 0, 0};
	struct Map
	{
		std::vector<int32_t> idx; //!< top-left tap in the half-size raw image, -1 = outside
		std::vector<uint8_t> wx, wy;
	} mapL_, mapR_;
	std::vector<float> rays_;
	float origin_[3] = {0, 0, 0}, originR_[3] = {0, 0, 0};
	std::vector<uint8_t> hl_, hr_;                      // half-size raw
	std::vector<uint8_t> rl_, rr_;                      // rectified
	std::vector<int32_t> line_;
	std::vector<uint8_t> inL_, inR_;                    // the left / right camera sees the pixel
	int pixels_ = 0;
	std::unique_ptr<SgmMatcher> matcher_;
	std::vector<uint16_t> disp_, dispR_, hintL_, hintR_, all_, allR_;
	std::vector<uint8_t> conf_, own_;
	std::vector<float> cov_, var_;
	struct Run
	{
		int y, from, to, parent, size, own, least; //!< least: the lowest disparity
		float cov, var;
	};
	std::vector<Run> runs_;
	Stats stats_;

	void DropSpeckles(std::vector<uint16_t> &disp, int least);
	void FillRows();
	void Alike();
};

//! Where the bottom pair's rectified pictures look (Configure's viewDir): 14 degrees below straight ahead. The cameras look 40
//! down, and around that the pictures (100 degrees tall) ended 13 degrees above the horizon, through a raised hand; the
//! cameras themselves see up to 30-40 degrees above it, and nothing is lost below: -64 degrees, the panels show -50
//! (2026-12-17).
inline void BottomPairView(double d[3])
{
	d[0] = 0, d[1] = -0.2419, d[2] = -0.9703;
}

//! Direction grid fed by one or more rigs, with temporal fusion and a floor prior.
class StereoDense
{
public:
	struct Params
	{
		int cols = 64, rows = 48;
		double azMinDeg = -70, azMaxDeg = 70; //!< horizontal, positive to the right
		double elMinDeg = -85, elMaxDeg = 60; //!< vertical, positive up
		int minSamples = 3;                   //!< valid pixels a cell needs
		double foregroundQuantile = 0.25;     //!< of the cell's ranges: low = favour the nearest surface (Meta: favor_foreground)
		double nearM = 0.25, farM = 10;
		double defaultDepthM = 4.0;           //!< where nothing is known and there is no floor
		double fuseGate = 0.18;               //!< relative inverse-depth change still taken as the same surface
		double fuseNoise = 0.04;              //!< relative inverse-depth noise of one measurement
		double processNoise = 0.02;           //!< relative inverse-depth change allowed in 100 ms (variance growth)
		int solidNeighbours = 3;              //!< this many of the 8 neighbours measuring the same surface: a change is taken at once
		double confirmAge = 0.3;              //!< else a second measurement must agree within this time (seconds)
		double maxAge = 0.4;                  //!< seconds a cell is kept without a new measurement while moving (4x still)
		double ghostAge = 0.1;                //!< and this long when the rigs see something farther around it
		double edgeBiasMin = 0.06, edgeBiasRamp = 0.10; //!< the low quantile counts only where it is this far (relative) below the median
		double deadband = 2.0;                //!< innovations below this many sigmas are mostly ignored (a still scene stays still)
		int fillPasses = 6;                   //!< relaxation passes per level of the membrane
		double fillTauStill = 0.28, fillTauMoving = 0.1; //!< time constants of the filled cells, seconds
		float line = 0.03f, leak = 0.03f;    //!< the fill (membrane.h): a change of the gray level that tears it, what passes there
		float soft = 0.3f;                   //!< how much a measurement beside such a line counts
		float prior = 0.04f, priorM = 2.5f;   //!< and how much a cell that nothing near tells anything about is taken to be that far
		double smoothRel = 0.06;              //!< output smoothing: neighbours within this relative inverse depth are averaged (0 = off)
		int smoothPasses = 2;                 //!< passes of that 3x3 average
		double settleRel = 0.08;              //!< an output change from this (relative) up goes through at once
		double settleTau = 0.35;              //!< a small one (under half settleRel) with this time constant, seconds
	};

	void Configure(const Params &p);
	//! Rigs are not owned; add before Compute. Each must be configured.
	void AddRig(StereoDenseRig *rig) { rigs_.push_back(rig), rigFresh_.push_back(1); }
	//! A rig whose Compute was skipped this time keeps its old disparities: leave it out of the next Update (default: all in).
	void SetRigFresh(size_t i, bool fresh) { if (i < rigFresh_.size()) rigFresh_[i] = fresh; }

	//! Head pose at this frame as a row-major 3x4 (device -> world); null = unknown: no temporal propagation.
	void SetPose(const double *world_from_device_3x4);
	//! Floor plane in the device frame: n . p + d = 0 with n pointing up (to the head); null = no floor prior.
	void SetFloor(const double plane_n_d[4]);

	//! The gray level where each cell is seen (its root, 0..1; CameraViews::CellGrays): what is not measured is filled as the parts that
	//! look the same, for the next Update. Without it, from all around.
	void SetGrays(const float *perCell) { grays_.assign(perCell, perCell + params_.cols * params_.rows); }

	//! Builds the grid from the rigs' current disparities (call after each rig's Compute). dt: seconds since the last Update.
	void Update(double dt = 0.1);

	int Cols() const { return params_.cols; }
	int Rows() const { return params_.rows; }
	float Depth(int cell) const { return depth_[cell]; }       //!< metres along the cell's direction from the device origin
	float Confidence(int cell) const { return conf_[cell]; }   //!< 0 for cells that were filled in
	const double *Direction(int cell) const { return &dirs_[cell * 3]; }
	enum Source : uint8_t { kNone = 0, kMeasured = 1, kFused = 2, kFloor = 3, kFilled = 4 };
	uint8_t CellSource(int cell) const { return src_[cell]; }
	//! measured by the last Update: not carried from an earlier one, not filled in
	bool Fresh(int cell) const { return (src_[cell] == kMeasured || src_[cell] == kFused) && age_[cell] == 0; }
	//! measured, by the last Update or an earlier one: not filled in, not the floor's guess
	bool Known(int cell) const { return src_[cell] == kMeasured || src_[cell] == kFused; }
	void ResetHistory();

	struct Stats { int measured = 0, fused = 0, floor = 0, filled = 0, held = 0, confirmed = 0; };
	const Stats &LastStats() const { return stats_; }

private:
	Params params_;
	std::vector<StereoDenseRig *> rigs_;
	std::vector<uint8_t> rigFresh_;
	std::vector<double> dirs_;
	static constexpr float kOld = 1e9f; //!< an age: never measured
	float azMin_ = 0, azScale_ = 0, elMax_ = 0, elScale_ = 0;
	std::vector<float> depth_, conf_, inv_, var_, age_, out_;
	std::vector<float> prevInv_, prevVar_, prevAge_, prevFill_, prevOut_; //!< the previous update's
	std::vector<float> predInv_, predVar_, predAge_, predFill_, predOut_; //!< the same seen from the new pose
	std::vector<float> pend_, pendAge_, predPend_, predPendAge_;          //!< a disagreeing measurement waiting for a second one, its age
	std::vector<float> hint_; //!< per cell, the farthest guess of the rigs for their hidden strips (inverse range, 0 = none)
	std::vector<float> measZ_, measV_, measQ_;
	std::vector<float> grays_, inside_, shown_;
	Membrane membrane_;
	std::vector<uint8_t> src_, has_, solid_;
	std::vector<float> sampleR_, sorted_, pad_, sumW_, sumV_;
	std::vector<float> rowR_, rowD_, rowX_;
	std::vector<int32_t> rowCell_, rowAt_, sampleCell_, cellStart_, fill_;
	float motion_ = 1; //!< 0 = the head has not moved since the previous update, 1 = it moves
	bool predicting_ = false;
	double pose_[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, prevPose_[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
	bool havePose_ = false, havePrevPose_ = false, haveFloor_ = false, haveHistory_ = false, haveOut_ = false;
	double floor_[4] = {0, 1, 0, 0};
	Stats stats_;

	int CellOf(float x, float y, float z) const;
	void RowCells(const int32_t *at, const float *disp, int n, const float *ray, int W, const float *origin, float fb);
	void Collect();
	void Measure();
	void Predict(float dt);
	void Fuse();
	void ApplyFloor();
	void Fill(float dt);
	void Output(float dt);
};
