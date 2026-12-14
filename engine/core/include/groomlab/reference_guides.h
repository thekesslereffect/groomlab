// SPDX-License-Identifier: Apache-2.0
#pragma once

// Guides from reference photos (a prototype): 1-3 photos of a groom, each with the camera that
// took it (camera_solve.h's pinhole: a reference camera lined up with the mesh) and a hair mask,
// give guides on the scalp that follow the hair the photos show. No learning, only image
// processing and geometry:
//
// 1. Each photo's 2D orientation field: a bank of Gabor filters (Paris et al. 2004, Chai et al.
//    2012) at a few scales gives every pixel the direction strands run in there and a confidence
//    (relative to the photo's own usual response). Outside the mask the photo is filled with the
//    hair's local mean first, so the outline is not read as strands; weak pixels inside the mask
//    take their strong neighbours' direction.
// 2. A shell around the scalp that the hair stays in: the visual hull of the masks (a voxel grid;
//    what the scalp and occluders hide counts as "could be hair behind"), and with one photo a
//    depth guessed from the silhouette (the scalp inflated: hair that reaches d past the scalp in
//    the photo is taken to reach about d in depth too).
// 3. Guides grown root to tip in steps: at each point every photo that sees it (not behind the
//    scalp or an occluder) says the strand lies in the plane through its camera and the 2D
//    direction there; the planes of all photos (weighted by confidence) and weak priors (keep going
//    the way it went; lie along the surface near it; fall with gravity where the photos say little)
//    give the 3D direction by least squares. The first direction: the axis on the scalp the
//    evidence along a short line through the root agrees with best. The 180 degree ambiguity: both
//    ways are grown; the one with more evidence, leaning toward gravity, wins, then neighbours vote.
//    A guide stops where the photos that see it say it left the hair, at the shell, or its length
//    (automatic: as far as the strand paths the photos show through its root run: strandPathLength).
//    Then it is lifted off the scalp toward the hair's thickness the silhouettes show over it
//    (ReferenceGuideOptions::volume), so voluminous hair is not combed flat. On curly hair
//    (lockCurls) the roots are first where the photos' locks grow from (detectLocks: streamlines
//    curling clearly; their root ends' rays onto the scalp), the even spread filling in; each guide
//    then follows a lock: the view and the sideways shift where the photo's
//    strands swing most clearly along it (fitLock: the swing's period, size and phase), the guide
//    moved onto that lock and given its curl (the lock's own path in that view, its other half a
//    quarter turn on, the handedness the other views agree with: structureField's directions; at
//    lockGain times the swing the photo shows, which reads about half a lock's);
//    kept when the photos agree with it better than with the smooth guide. The rest take their
//    traced neighbours' curl.
//    Wavy hair (lockPaths): locks as objects, two scales. The fine directions follow each wave (at a
//    crest the strands run across the lock: the back of loose curls reads as sideways bands), so the
//    paths and lengths come from a coarse flow: in each view the locks' lines traced from seed roots
//    over the scalp along the fine directions averaged over half a wave, each holding its own way (a
//    lock turns slowly; a flow across it is a crest, not a turn; where the flow says little it falls),
//    the clearest kept as locks and all of them laid into the view's coarse flow, which the grower and
//    the lengths then read. A lock two views trace from the same root is triangulated (where each
//    point's ray crosses the other view's line: its epipolar line); one seen once lies on the hair's
//    surface (its thickness off the scalp under it). A lock's centreline takes the nearest root's
//    place where the views agree with it at least as well as with the guide grown there. The fine
//    scale gives the texture inside: each guide's wave as a view shows it along it (fitLock), baked
//    in at waveGain times its swing; guides no view shows one for take their neighbours'.
// 4. Symmetry (world X or the scalp's topology, scalp_mirror.h): every photo also judges each
//    point's mirror image, so one three-quarter view covers both sides; the guides come in
//    mirrored pairs (one grown, the other its mirror, as Mirror Group makes them).
// 5. The look: the masked pixels' color (white-balanced by the hair's highlights; a dim photo
//    brightened, a well exposed one as it is) as a hair appearance color (hair_color.h), its base
//    color and the nearest melanin and redness (melaninOfAppearance: the highlight's share fitted,
//    a soft light's dark brown stays dark), the color at the roots and at the tips.
// 6. The measured look (reference_look.cpp): clumps (the brightness's period and swing across the
//    flow), curls or waves (the fine direction's swing along it, in every view), flyaways (thin
//    ridges past the outline) and frizz (ridges crossing the flow), tips, and where the skin shows (thinning), each turned into
//    the graph value it suggests (calibrated on a synthetic look sweep). Rough: a starting point.
//
// 7. Checks: compareToPhoto, a groom against a lined-up photo (its silhouette's IoU, reach round the
//    head, hairline, color); photoHairCover, where photos show hair on a whole head (the hairline).
//    Tests: a known groom photographed from four sides and grown back (test_reference_guides.cpp).
//
// Validation, pictures and the numbers: tools/research/reference_guides (build/probe/fromref).

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "groomlab/camera_solve.h"
#include "groomlab/guide_rooting.h"
#include "groomlab/math.h"
#include "groomlab/scalp_mesh.h"

namespace groomlab {

// An image as floats, rows top to bottom, `channels` values a pixel (1 gray, 3 RGB).
struct RefImage {
    int width = 0, height = 0, channels = 0;
    std::vector<float> pixels;

    bool empty() const { return width <= 0 || height <= 0 || pixels.empty(); }
    float at(int x, int y, int c = 0) const {
        return pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) *
                          static_cast<std::size_t>(channels) + static_cast<std::size_t>(c)];
    }
    // Bilinear, pixel (x, y)'s center at (x + 0.5, y + 0.5), clamped at the borders.
    float sample(float u, float v, int c = 0) const;
    // The image scaled to `width` x `height` (area average down, bilinear up).
    RefImage resized(int width, int height) const;
    // Gray (the channels' mean) as one channel.
    RefImage gray() const;
};

// An image file (as loadTexture reads it: PNG, JPEG, TGA, ...) as `channels` (1, 3 or 4: RGBA)
// floats 0-1 as stored (8-bit sRGB stays encoded). Throws TextureError.
RefImage loadRefImage(const std::string& path, int channels);

// A pinhole camera (camera_solve.h): the pose (camera axes to world, the eye), the focal length
// in pixels of an image `width` x `height`; pixels from the top-left, v down.
struct RefCamera {
    CameraPose pose;
    double focalPx = 0.0;
    double width = 0.0, height = 0.0;
    double offsetU = 0.0, offsetV = 0.0;  // the principal point's offset from the image's center, pixels (a crop's)

    Vec3f eye() const;
    Vec3f axis(int i) const;  // the camera's X (right), Y (up), Z (back: it looks down -Z) in world space
    // The point in pixels and its depth along the view; false behind the camera.
    bool project(const Vec3f& p, float& u, float& v, float* depth = nullptr) const;
    // The ray through pixel (u, v) (pixels from the top-left; a pixel's middle at +0.5): unit, from the eye.
    Vec3f ray(float u, float v) const;
    // The same camera for an image `scale` times the size.
    RefCamera scaled(double scale) const;
    // The same camera for the part of its image from (x0, y0), `w` x `h` pixels.
    RefCamera cropped(double x0, double y0, double w, double h) const;
};

// The part of an image from (x0, y0), w x h pixels (inside it).
RefImage cropImage(const RefImage& image, int x0, int y0, int w, int h);

// ---- 1. Orientation ---------------------------------------------------------------------------

// How the strands' directions are read (orientationField):
// - MultiScale: an even Gabor bank (`orientations` filters, `wavelength`) summed over `scales`
//   octaves; the confidence the peak's lead over the mean against the image's usual lead.
// - Variance: one fine bank of 180 quadrature Gabor filters (Neural Haircut's: sigma 1.8 pixels
//   across the strands, 2.4 along, 0.23 cycles a pixel; times wavelength / 4.35, so the bank follows
//   `wavelength` and the working size), on the image band-passed by a difference of Gaussians (0.4
//   and 10 pixels, scaled alike); the direction the strongest filter's, the confidence from the
//   circular variance of the filters' energy round it, Var = sum_b w_b min(|a - b|, pi - |a - b|)^2
//   (w_b a filter's share of the energy), as 1 / Var^2: high where one direction stands out, low
//   where strands cross or curl (the energy spreads over many directions) and on noise. 1 / Var^2
//   is mapped to 0-1 between an even spread (no direction: 0) and the bank's own clean stripes (1),
//   its square root (stripes 25% off the bank's frequency: 0.6), times the filters' strength against
//   the image's usual (flat patches give little).
enum class OrientationMethod { MultiScale, Variance };
const char* orientationMethodName(OrientationMethod m);
OrientationMethod orientationMethodFromName(const std::string& name);  // multiscale, variance; throws

struct OrientationOptions {
    OrientationMethod method = OrientationMethod::MultiScale;
    int orientations = 32;        // filters over 180° (MultiScale; Variance uses 180)
    float wavelength = 4.0f;      // pixels across a strand (the carrier's period) at the finest scale
    int scales = 3;               // octaves: the image and its halves, each filtered at `wavelength` (MultiScale)
    float confidenceFloor = 0.2f; // pixels below this confidence take their neighbours' direction
    bool fillWeak = true;         // weak pixels take their strong neighbours' direction
    float edgeWidth = 1.0f;       // wavelengths from the mask's edge over which the confidence fades in (the outline is not strands)
    float smoothSigma = 1.5f;     // pixels: the final blur of the direction field inside the mask
    // The coarse (lock-scale) flow guidesFromReference reads paths and lengths from: the fine field's
    // doubled-angle vectors (each weighted by its confidence) blurred over 2% of the working size;
    // bilateral: each neighbour also weighted by how well it agrees with the plain blur's direction
    // there (EnergyHair's orientation-similarity blur), so a lock's flow does not bleed across a part
    // or a crossing lock.
    bool bilateralCoarse = false;
};

// The strands' 2D direction at each pixel: an angle in [0, pi) from +u toward +v (v down), a
// confidence 0-1, and the smoothed field as doubled-angle vectors (c cos 2a, c sin 2a) that
// sample() reads.
struct OrientationField {
    int width = 0, height = 0;
    std::vector<float> angle;
    std::vector<float> confidence;
    std::vector<float> tensor;  // 2 a pixel, smoothed

    // The direction (unit, in pixels: u right, v down) and its confidence at (u, v); false outside.
    bool sample(float u, float v, float& du, float& dv, float& conf) const;
    // RGB8: hue the direction, brightness the confidence (a picture to check it by).
    std::vector<std::uint8_t> colors(bool smoothed = true) const;
};

// `gray`: one channel; `mask` (one channel 0-1, may be empty: everywhere) bounds the work and the
// diffusion.
OrientationField orientationField(const RefImage& gray, const RefImage& mask, const OrientationOptions& options = {});

// Strand directions another tool worked out, as an image (a learned model's output; ground truth):
// - DoubledAngle: R, G = 0.5 + 0.5 c (cos 2a, sin 2a), the angle a from the image's right toward its
//   up, c the confidence (the vector's length): SynthHair's "2d_orientation" (Karmann et al. 2026, its
//   H2M2 attributes model's output, run outside GroomLab: its code and weights are CC BY-NC).
// - Direction: RGB = 0.5 + 0.5 (toward the camera, right, up), each strand's 3D way root to tip, alpha
//   (a 4th channel) the hair: SynthHair's "hair_growing_direction" label. Its line in the picture; the
//   confidence the alpha, fading out where the strand points at the camera (under 0.3 of it in the
//   picture's plane).
// The image is read at any size (the mask's, when one is given, else its own); outside the mask the
// confidence is 0. `smoothSigma` pixels: a blur of the doubled-angle vectors inside the mask (0: none).
enum class OrientationImageFormat { DoubledAngle, Direction };
const char* orientationImageFormatName(OrientationImageFormat f);
OrientationImageFormat orientationImageFormatFromName(const std::string& name);  // doubled_angle, direction; throws
OrientationField orientationFieldFromImage(const RefImage& image, const RefImage& mask, OrientationImageFormat format,
                                           float smoothSigma = 0.0f);

// How well a field agrees with a true one (orientationFieldFromImage of a ground-truth label): over the
// truth's pixels (each weighted by its confidence, inside `mask` when given), the angle between the
// lines (0-90 degrees, sign free), the field's smoothed direction read where the truth is (the field
// may be any size).
struct OrientationAgreement {
    std::size_t pixels = 0;      // the truth's pixels counted
    double meanError = 0.0;      // degrees, confidence weighted
    double medianError = 0.0;    // degrees
    double within20 = 0.0;       // the weighted share within 20 degrees
    double coverage = 0.0;       // the weighted share where the field says anything (confidence over 0.05)
};
OrientationAgreement compareOrientation(const OrientationField& field, const OrientationField& truth, const RefImage& mask = {});

// The field smoothed over `sigma` pixels inside the mask (a lock's flow, past its curls): the
// doubled-angle vectors, which carry each pixel's confidence, averaged; `bilateral`: each neighbour
// also weighted by its agreement with the plain average's direction at the pixel (exp(-(1 - cos 2d)
// / 0.18)), sampled every sigma / 4 pixels.
OrientationField coarseField(const OrientationField& field, const RefImage& mask, float sigma, bool bilateral = false);

// Curls in a photo: along the coarse flow (streamlines), the fine direction's swing to either side of
// it, its period (autocorrelation's first peak) and its amplitude.
struct CurlEstimate {
    int streamlines = 0;         // traced
    float periodicShare = 0.0f;  // of those, the share with a clear period
    float wavelengthPx = 0.0f;   // the period along the flow (median), pixels
    float amplitude = 0.0f;      // the swing's amplitude (median), radians
};
CurlEstimate measureCurl(const OrientationField& fine, const OrientationField& coarse, const RefImage& mask);


// ---- 6-10. The measured look (reference_look.cpp) ----------------------------------------------

// Clumps and color variation: profiles of the log brightness across the flow (perpendicular to the
// coarse field, inside the mask). Clumps make it rise and fall: the period is their spacing, the
// swing how tight they are (dark gaps between locks); finer than ~2 pixels, the strands' own spread.
struct ClumpEstimate {
    int profiles = 0;            // traced
    float periodicShare = 0.0f;  // of those, the share with a clear period
    float spacingPx = 0.0f;      // the period across the flow (median), pixels
    float contrast = 0.0f;       // the clump-scale swing: std of the smoothed, detrended log brightness (median)
    float strandSpread = 0.0f;   // the strand-scale swing: std of the log brightness finer than ~2 pixels (median)
    float clumpPeak = 0.0f;      // the autocorrelation at the period (median): how regular the clumps are
    float coherentSpread = 0.0f; // the strand-scale swing that runs along the flow (a strand's own color: the same a
                                 // few pixels further along), sqrt of the fine profiles' covariance (median)
};
// `luminance`: linear, one channel, at the fields' size.
ClumpEstimate measureClumps(const RefImage& luminance, const OrientationField& coarse, const RefImage& mask);

// Flyaways and frizz: thin lines (the Hessian's ridges at a strand's scale, Frangi-like) that leave
// the hair's body (flyaways: past its outline) or cross its flow inside (frizz).
struct StrayEstimate {
    float outlinePx = 0.0f;     // the body's outline (the mask opened: thin strays off, closed)
    float strayPx = 0.0f;       // ridge pixels outside the body, within reach of it
    float strayDensity = 0.0f;  // strayPx / outlinePx
    float ridgeShare = 0.0f;    // inside the body: the share of pixels on a ridge
    float crossShare = 0.0f;    // of those, the share crossing the flow by more than 30 degrees
    float contrast = 0.0f;      // the hair's gray against the backdrop's (|median difference|): what a stray shows as
};
// `gray`: as stored (sRGB) 0-1, one channel; `near` (may be empty): where strays may be (the hair's
// reach from the scalp), one channel.
// `picture` (diagnostics): RGB8 at the field's size: the photo dimmed, the body's outline white, strays red,
// ridges inside green (crossing the flow: yellow).
StrayEstimate measureStrays(const RefImage& gray, const OrientationField& coarse, const RefImage& mask, const RefImage& near = {},
                            std::vector<std::uint8_t>* picture = nullptr);

// A Scatter density factor (0-1) from the share of the skin hair covers (scalpCoverage): hair a
// little thinner barely shows the skin, so the factor falls faster than the cover (calibrated).
float densityOfCoverage(float coverage);

// ---- 2-4. Shell and guides --------------------------------------------------------------------

// An artist's flow hint on a photo (optional): a line drawn along the hair, in the photo's pixels,
// root end first when `directed` (else only its line counts and the usual rules pick the way).
struct RefHintStroke {
    std::vector<std::array<float, 2>> points;
    bool directed = true;
};

// A touch-up of the hair mask painted on a photo (optional): a brush line in the photo's pixels,
// `radius` pixels wide on either side; `include` marks hair (sure hair for the refinement, and hair
// in the mask whatever the refinement says), else backdrop (sure backdrop, and never hair).
struct RefMaskStroke {
    std::vector<std::array<float, 2>> points;
    float radius = 8.0f;
    bool include = true;
};

struct ReferenceView {
    RefCamera camera;      // for the image's own size (the view's image may be given at any size: scaled)
    RefImage image;        // RGB (or gray) 0-1, as stored
    RefImage mask;         // one channel 0-1; empty: everything not the image's corner color (a plain backdrop)
    std::vector<RefMaskStroke> maskStrokes;  // touch-ups over the mask (given or automatic), photo pixels
    std::shared_ptr<const OrientationField> field;  // given (tests): used as it is, at the mask's size
    // Flow hints (optional, never required): strokes, and/or an overlay painted in any image editor
    // (RGBA at the photo's size: the strokes opaque on a transparent layer; each stroke's way read
    // from a brightness ramp along it, dark at the root end and light at the tip, where it has one,
    // else only its line). Near a hint its line replaces the photo's directions (blended out over
    // ReferenceGuideOptions::hintLineRadius), and its way decides which way guides leave their roots
    // (over hintRadius).
    std::vector<RefHintStroke> hints;
    RefImage hintOverlay;  // 4 channels
    // The strands' directions from another tool (optional: orientationFieldFromImage's formats), at
    // any size over the whole photo: read instead of the Gabor filters' (cropped and scaled as the
    // photo is). A learned model's soft hair matte goes in `mask`.
    RefImage orientationImage;  // 3 or 4 channels
    OrientationImageFormat orientationFormat = OrientationImageFormat::DoubledAngle;
};

enum class ReferenceSymmetry { None, WorldX, Topology, Auto };

// How the locks each view traces (lockPaths) become 3D centrelines:
// - Match: a lock two views trace from the same seed root triangulated (where each point's ray
//   crosses the other view's line), one seen once placed on the hair's surface.
// - Merge (lift first, merge in 3D: HairGS's order of operations): each view's traced lines are
//   strokes the machine drew. Each is lifted (LockMergeOptions::lift: along its rays at the hair's
//   thickness over its root, as Match places a lock one view sees, or onto the photos' hull) and
//   fitted (guide_fit.h fitStrokes: alone, or with the same lock's lines on other views where one
//   guide fits them all), cut to the part its lines cover (the lift's join down to the scalp is not
//   the lock's), pieces repeating a longer one dropped, the rest joined end to end in 3D
//   (guide_merge.h, thresholds relaxing: LockMergeOptions), each chain rooted on the scalp
//   (guide_rooting.h: the end nearer the scalp first, joined to it, out of the head) and kept when
//   all the photos score it well (PhotoScorer). The kept chains then compete for roots as Match's.
enum class LockJoin { Match, Merge };

// LockJoin::Merge's thresholds, in head radii R (the scalp's fitted sphere) where lengths.
struct LockMergeOptions {
    // Where a line is lifted to before the fit: Surface, along each ray at the hair's thickness over
    // the lock's root (Match's single-view placement); Shell, the first point of the hair's shell (the
    // photos' hull) along it (liftStroke, as a drawn stroke). A hull from a few photos is far fatter
    // than the hair where few photos carve it: the shell lift lands out on it.
    enum class Lift { Surface, Shell };
    Lift lift = Lift::Surface;
    bool fit = true;               // the pieces fitted to their lines on every photo (false: the lift alone)
    bool fuse = true;              // lines of one lock on several photos fitted as one piece (fitStrokes' association)
    float distanceStart = 0.1f;    // R: the first merge level's search radius (about a lock's width)
    float distanceEnd = 0.3f;      // R: the last level's (HairGS's 2 -> 4 mm is a strand segment; see guide_merge.h)
    float angleStart = 20.0f;      // degrees: the first level's largest turn from piece to piece (HairGS's)
    float angleEnd = 40.0f;        // the last level's (HairGS's)
    int levels = 4;                // levels from start to end, log-linear
    float duplicateDistance = 0.06f;  // R: a piece with most of its points this close along a longer one is that one again
    float minPieceLength = 0.15f;  // R: shorter pieces (once cut to what their lines cover) are dropped before merging
    float minScore = 0.45f;        // a chain's score against all the photos (PhotoScorer) at least, or it is dropped
};

// How the look fit takes the light's color out (ReferenceLookFit).
enum class LookBalance { None, Gray, Highlights, Auto };

struct ReferenceGuideOptions {
    int guideCount = 300;               // roots spread over the scalp (blue noise); fewer survive (bald, unseen)
    std::vector<StrandRoot> roots;      // these roots instead
    float maxLength = 0.0f;             // 0: automatic, how far the photos show the hair reaching past the scalp (1.2
                                        // times its 90th percentile; the scalp's size without one); below 0:
                                        // -maxLength times the rim the silhouettes show past the scalp
    float minLength = 0.0f;             // shorter guides are dropped; 0: three steps
    float lengthTrim = 0.86f;           // a guide that reaches a given maxLength (its tip never seen) is cut to this share
    float step = 0.0f;                  // 0: maxLength / 80, at least ~1.5 pixels in the views
    int points = 16;                    // points a guide (more for a guide carrying a lock's curl: a dozen a turn)
    float scalpOffset = 0.0f;           // kept above the scalp; 0: 0.4% of the scalp's size
    ReferenceSymmetry symmetry = ReferenceSymmetry::Auto;
    float symmetryCenter = 0.0f;        // the world X plane (WorldX)
    int maxImageSize = 768;             // images are worked on at most this many pixels across (their subject's part)
    bool cropToSubject = true;          // work on the part of each photo the scalp and its hair can reach (finer detail)
    int subjectSize = 512;              // a subject photographed at twice this size or more (its strands resolved) is
                                        // worked at this size (0: never): the orientation filters work in pixels and
                                        // read the strands' texture there, not the hair's flow (the wolf photo, 1253
                                        // pixels: IoU 0.62 -> 0.65); from 1.5x to 2x it blends in, smaller is kept
                                        // (the synthetic heads, ~650 pixels, lose 1-4 degrees at 512)
    int refineMask = -1;                // refine the mask by color (GrabCut-like): -1 automatic masks only, 0 never, 1 always
    OrientationOptions orientation;
    std::vector<std::shared_ptr<const ScalpMesh>> occluders;  // more surfaces hiding hair (head, body)
    int shellResolution = 96;           // voxels along the longest side
    int inflate = -1;                   // single-view depth bound: -1 when there is one view, 0 off, 1 on
    float inflateFactor = 1.0f;         // depth allowed per unit the silhouette reaches past the scalp
    float surfacePrior = 0.15f;         // weight of "lie along the surface" (one view decides depth by it)
    float volume = 0.75f;               // guides lifted off the scalp to this share of the hair's thickness the
                                        // silhouettes show over each spot (the shell's, at most half the length;
                                        // rising from the root); 0: as grown (lying where the flow took them)
    float continuityPrior = 0.1f;     // weight of "keep going the same way"
    float gravityPrior = 0.15f;        // weight of "flow down along the surface" (where the views say little)
    float orientationWeight = 1.0f;     // how much the photos' strand directions count (0: priors and silhouettes only)
    float downBias = 1.0f;              // the way a guide leaves its root: toward gravity (hair hangs, fur lies back and down)
    float hintRadius = 0.08f;           // the reach of a hint stroke's way (which way guides leave their roots), a share
                                        // of the photo's larger side
    float hintLineRadius = 0.025f;      // the reach of its line over the photo's own directions (narrower: a stroke is
                                        // coarser than the strands the photo shows)
    float hintWeight = 3.0f;            // how strongly directed hints choose the way guides leave their roots
    int curlFlow = -1;                  // guides follow the locks' coarse flow, not each curl: -1 when curls are seen, 0, 1
    Vec3f up{0.0f, 1.0f, 0.0f};         // gravity is -up
    std::uint64_t seed = 1;
    bool keepFields = false;            // return the orientation fields (diagnostics)
    LookBalance lookBalance = LookBalance::Auto;  // the look: how the light's color is taken out
    float lookQuantile = 0.65f;         // the look: which share of the hair's pixels is darker than its color (the lit side above 0.5)
    bool lookExposure = true;           // the look: a dim photo brightened (its white point lifted to a well exposed photo's)
    // Curly hair: each guide follows its own lock's curl (lockCurls): the curl the photo shows along it
    // (its swing's period, size and phase where a view sees the guide's lock broadside) baked into
    // the guide's points as a helix; guides no view traces take their traced neighbours' curl.
    bool lockCurls = true;
    // Whether the curls and waves the photos show are baked into the guides' points (lockCurls on
    // curly hair, the fine wave on wavy). Off (the default): every guide is its lock's smooth
    // centreline in `points` points, the curls measured (look, lockWavelength) for a Curl node to
    // put on the strands.
    bool bakeCurls = false;
    float lockGain = 2.4f;             // the curl's radius from the swing the photo shows (strands of a lock
                                        // out of phase and the field's smoothing read it about half: the
                                        // synthetic locks' calibration)
    // Locks as objects (wavy hair, where the fine directions follow each wave, not the lock): in each
    // view the locks' paths traced from their roots along the coarse flow (laid into it), matched across
    // views and triangulated, their centrelines in roots' places where the views agree with them as well
    // as with the grown guides, each guide carrying the fine wave a view shows (lockPaths, see 3. above).
    // -1 on wavy hair (curly hair keeps lockCurls' tracing), 0 off, 1 on.
    int lockPaths = -1;
    LockJoin lockJoin = LockJoin::Match;  // how the traced locks become 3D centrelines (see LockJoin)
    LockMergeOptions lockMerge;
    float waveGain = 1.2f;             // the fine wave's size on a guide from the swing the photo shows (larger
                                        // reads as frizz on the loose curls tried: IoU and flow fall)
    // Every guide rooted on the scalp at the end (guide_rooting.h: the end nearer the scalp the root,
    // a root off it joined to it or dropped, a pass through the head cut; the head the first
    // occluder, else the scalp). Lock centrelines go through it before they take a root's place.
    GuideRootingOptions rooting;
};

struct ReferenceGuide {
    std::vector<Vec3f> points;   // root first
    StrandRoot root;
    int mirrorOf = -1;           // the guide this one mirrors (symmetry), else -1
    float confidence = 0.0f;     // the evidence's mean confidence along it
    std::string stop;            // why it ended: "length", "mask", "shell", "unseen", "scalp"
    // Its lock (curly hair, lockCurls): 0 none, 1 traced in a photo, 2 filled from traced neighbours;
    // the curl baked into its points (radius and length of a turn, scene units), and how tight the
    // lock is (0-1: a clear ringlet near 1, a loose wave lower), what its strands' clump takes.
    int lock = 0;
    float lockRadius = 0.0f, lockWavelength = 0.0f, lockStrength = 0.0f;
    int lockView = -1;           // the view it was traced in
    float photoLength = 0.0f;    // the longest strand path the photos show through its root (0: none)
    float score = 0.0f;          // how well the photos agree with it (PhotoScorer's score, all views)
};

struct ReferenceLookFit {
    bool ok = false;
    int samples = 0;
    std::array<float, 3> appearance{0, 0, 0};      // linear RGB: the hair's median color
    std::array<float, 3> baseColor{0, 0, 0};       // hairBaseOfAppearance(appearance)
    float melanin = 0.0f, redness = 0.0f;          // the melanin color nearest it
    float melaninError = 0.0f;                     // the fit's RMS (log appearance)
    float valueRandomness = 0.0f;                  // the spread of brightness (std / mean of luminance)
    std::array<float, 3> rootAppearance{0, 0, 0};  // along the guides: their first third
    std::array<float, 3> tipAppearance{0, 0, 0};   // their last third
    std::array<float, 3> whiteBalance{1, 1, 1};    // what the colors above were multiplied by (light and exposure out)
    float exposure = 1.0f;                         // the exposure part of it
    // Curls (measureCurl over the views): curly when a clear share of the flow swings with a period
    // (or a smaller share swings widely: waves, curls seen in places);
    // then a Curl node's frequency (turns per unit of length) and radius, in scene units.
    bool curly = false;
    bool wavy = false;  // waves the strands' own paths take (not curly): guides follow them
    float curlShare = 0.0f, curlAmplitudeDeg = 0.0f;
    float curlFrequency = 0.0f, curlRadius = 0.0f;
    // The measured look (6-10), each with the graph value it suggests (calibrated on the synthetic
    // look sweep, tools/research/reference_guides/look_sweep.py). Clumps (measureClumps): their spacing
    // across the flow (scene units) and the profile's swing -> a Clump's size (clumpBy size) and strength.
    bool clumped = false;
    float clumpSpacing = 0.0f, clumpContrast = 0.0f, clumpRegularity = 0.0f;
    float clumpSize = 0.0f, clumpStrength = 0.0f;
    // Flyaways and frizz (measureStrays) -> a Flyaway's fraction, a frizz Noise's fraction (0: none).
    float strayDensity = 0.0f, crossShare = 0.0f;
    float flyawayFraction = 0.0f, frizzFraction = 0.0f;
    // Color variation: the strands' and the clumps' spread of brightness -> HairColor's melaninRandom
    // and clumpShare; the tips (lighter or darker than the roots) -> tipColor (base color) and tipStrength.
    float strandSpread = 0.0f, coherentSpread = 0.0f;
    float melaninRandom = 0.0f, clumpShare = 0.5f;
    float tipStrength = 0.0f;
    std::array<float, 3> tipColor{0.55f, 0.42f, 0.28f};
    // Density: the share of the scalp the views see that hair covers (ReferenceGuidesResult::scalpCoverage).
    float coverage = 0.0f;
};

struct ReferenceGuidesResult {
    std::vector<ReferenceGuide> guides;
    ReferenceSymmetry symmetry = ReferenceSymmetry::None;  // the one used (Auto resolved)
    int rootsTried = 0;
    int rootsUnseen = 0;   // no view (or mirror) sees them
    int rootsBald = 0;     // seen, but no hair over them
    int rootsShort = 0;    // grown shorter than minLength
    float step = 0.0f, maxLength = 0.0f, scalpOffset = 0.0f;
    float shellFill = 0.0f;  // the shell's share of its grid
    // Locks (lockCurls on curly hair): guides that follow a lock a photo shows, guides that took
    // their neighbours' curl, and the traced locks' mean radius and turn length (scene units).
    int locksTraced = 0, locksFilled = 0;
    // The locks the views show (each a streamline curling clearly: detectLocks) and the roots taken
    // where they grow from (their root ends' rays onto the scalp), before the even spread fills in.
    int locksDetected = 0, lockRoots = 0;
    float lockRadius = 0.0f, lockWavelength = 0.0f;
    // Lock paths (lockPaths), each view's: the locks traced (detected: lines from the roots along the
    // coarse flow, none running along a clearer one), those another view traces from the same root
    // (matched), of those the ones whose rays meet (triangulated: a 3D centreline), the rest placed
    // from that view alone (on the hair's surface, the hair's thickness off the scalp).
    struct LockViewCounts {
        int detected = 0, matched = 0, triangulated = 0, singleView = 0;
    };
    std::vector<LockViewCounts> lockViews;
    // LockJoin::Merge's steps (lockViews then: detected the view's lines, matched those fitted with
    // another view's line of the same lock, triangulated the same, singleView the rest).
    struct LockMergeCounts {
        bool on = false;
        int pieces = 0;        // lines traced, every view
        int lifted = 0;        // lifted onto the shell and rooted (the rest: no scalp under them)
        int fitted = 0;        // pieces after the fit (a group of lines of one lock is one)
        int fused = 0;         // of those, fitted to lines on two photos or more
        int tooShort = 0;      // dropped: too short once cut to what their lines cover
        int duplicates = 0;    // dropped: repeating a longer piece
        int merges = 0;        // joins
        std::vector<int> mergesPerPass;
        std::vector<float> passDistance, passAngle;  // each pass's thresholds (head radii, degrees)
        int chains = 0;        // after joining
        int rootDropped = 0;   // dropped by rooting (no scalp near either end, or too short once cut at the head)
        int gatedOut = 0;      // dropped: the photos score them below minScore (or say they explain nothing)
        int kept = 0;          // chains handed on to compete for roots (lockGuides of them took one)
        float headRadius = 0.0f;
        float pieceLength = 0.0f, chainLength = 0.0f;  // means, head radii
        float meanScore = 0.0f;  // the kept chains' mean score
    };
    LockMergeCounts lockMerge;
    int lockGuides = 0; // guides on lock centrelines (each in a root's place, where the views agree with it at
                         // least as well as with the guide grown there)
    // Scalp rooting (guide_rooting.h): of the lock centrelines placed (each a line the photos show,
    // rooted before it competes for a root: flipped ones ran tip first), and the last pass over every
    // guide (cut where they passed through the head, dropped).
    GuideRootingCounts lockRooting, rooting;
    float score = 0.0f;  // the guides' mean score against the photos (PhotoScorer)
    float rimLength = 0.0f;  // how far the hair reaches past the scalp's outline in the views (scene units, its rim)
    float reachLength = 0.0f;  // the same, its 90th percentile (what an automatic length starts from)
    float strandLength = 0.0f; // the strands' paths in the photos, their upper quartile (strandPathLength): long
                               // hair lying over the head, whose outline says little of its length
    ReferenceLookFit look;
    // Each scalp vertex: the share of it hair covers in the views that see it face on (0-1; -1 unseen):
    // a Scatter density map (thinning) once mapped (densityOfCoverage).
    std::vector<float> scalpCoverage;
    std::vector<OrientationField> fields;  // keepFields: one a view, at the working size
    std::vector<RefImage> masks;           // keepFields: the masks used, at the working size
    std::vector<std::array<int, 4>> crops; // keepFields: the part of each photo they cover (x0, y0, w, h; photo pixels)
    double seconds = 0.0;
};

// Whether the scalp is symmetric: in topology (its mirror pairs most vertices: ScalpMirror), or in
// shape (nearly all its points mirrored across its middle land on its surface: a sculpted or morphed
// head, the mirror's partners then its nearest spots).
bool scalpLooksSymmetric(const ScalpMesh& scalp);

ReferenceGuidesResult guidesFromReference(const ScalpMesh& scalp, const std::vector<ReferenceView>& views,
                                          const ReferenceGuideOptions& options = {});

// What a host's Reference window shows over one photo, as guidesFromReference would work on it
// (the same crop, working size, mask and orientation field): the hair mask (automatic and refined,
// or the given one, the touch-up strokes applied) at the working size, the part of the photo it
// covers, and the orientation field as short line segments in the photo's pixels (one every
// `lineSpacing` photo pixels where the field is confident inside the mask: x0, y0, x1, y1). On wavy
// hair (lockPaths) the locks traced in the photo (root end first, photo pixels) and their flow.
struct ReferenceViewPreview {
    RefImage mask;                    // one channel 0-1, `crop`'s part of the photo at the working size
    RefImage confidence;              // the orientation's confidence (0-1) per pixel, same size, 0 off the mask
    std::array<int, 4> crop{0, 0, 0, 0};  // x0, y0, w, h in photo pixels
    std::vector<std::array<float, 4>> flowLines;
    std::vector<std::vector<std::array<float, 2>>> locks;
};
ReferenceViewPreview previewReferenceView(const ScalpMesh& scalp, const ReferenceView& view,
                                          const ReferenceGuideOptions& options = {}, float lineSpacing = 0.0f);

// The shell alone (tests, diagnostics): whether points lie in it, for these views at their sizes
// (masks given), the scalp and occluders.
class ReferenceShell {
public:
    ReferenceShell(const ScalpMesh& scalp, const std::vector<ReferenceView>& views, const ReferenceGuideOptions& options,
                   float maxLength);
    bool inside(const Vec3f& p) const;
    float fill() const;  // inside voxels / all
    const Vec3f& lo() const { return lo_; }
    float cell() const { return cell_; }

private:
    friend struct ReferenceShellBuilder;
    ReferenceShell() = default;
    Vec3f lo_;
    float cell_ = 1.0f;
    int nx_ = 0, ny_ = 0, nz_ = 0;
    std::vector<std::uint8_t> voxels_;
};

// ---- How a groom compares with a photo ----------------------------------------------------------

// The melanin and redness (HairColor's) whose appearance (hairAppearanceColor) is nearest a hair's
// color seen in a photo (linear, white balanced), its highlight fitted up to the even dome's; the
// RMS error in log RGB.
float melaninOfAppearance(const std::array<float, 3>& appearance, float& melanin, float& redness);

// How much each point of a whole head shows hair in the lined-up photos (the share of the photos
// that see it from the front, not hidden behind the head, whose hair mask covers it), -1 where none
// sees it: where the hair meets the face, ears and neck. `scalp` is where hair may grow (the masks
// are learnt from it: a first guess at the hair region), the head an occluder.
std::vector<float> photoHairCover(const ScalpMesh& scalp, const ScalpMesh& head, const std::vector<ReferenceView>& views,
                                  const ReferenceGuideOptions& options = {});

class StrandSet;

// A groom's hair against a lined-up photo's (compare_to_photo): the strands' silhouette through the
// photo's camera (each strand a line a couple of pixels wide, hidden behind the scalp, the gaps
// between neighbours closed) against the photo's hair mask (previewReferenceView's, at the photo's
// size), and the hair's colors.
struct PhotoComparison {
    int width = 0, height = 0;
    std::vector<std::uint8_t> photoHair, groomHair;  // the two masks, photo pixels (1 hair)
    int photoPixels = 0, groomPixels = 0, both = 0;
    double iou = 0.0;
    double missedShare = 0.0;  // of the photo's hair, the share the groom does not cover
    double extraShare = 0.0;   // of the groom's hair, the share outside the photo's
    // Round the head in the picture (its middle projected): how far the photo's hair reaches past
    // the groom's (missing, > 0) and the groom's past the photo's (extra, > 0), scene units at the
    // head's distance, the mean over that part's directions. top: the 90 degrees up; left and right
    // of the picture; lower: the rest.
    struct Region {
        std::string name;
        double missing = 0.0, extra = 0.0;
    };
    std::vector<Region> regions;
    // The hairline: down each column of the head's middle third, where the hair from the top ends on
    // the head (the face, an ear, the neck; each mask's small holes closed), the groom's below the
    // photo's when > 0, the median, scene units; hairlineFound false when too few columns show it.
    // (Pieces of the photo's hair not over the scalp, a dark patch of backdrop, are left out.)
    bool hairlineFound = false;
    double hairlineOffset = 0.0;
    double unitsPerPixel = 0.0;  // at the head's distance
    // The hair's color: the photo's as the look reads it (linear: inside its hair by two pixels, the
    // lookQuantile per channel, white balanced by the border, a dim photo brightened) and the groom's
    // strands' appearance (linear, their mean), each's nearest melanin and redness.
    std::array<float, 3> photoColor{0, 0, 0}, groomColor{0, 0, 0};
    float photoMelanin = 0.0f, photoRedness = 0.0f, groomMelanin = 0.0f, groomRedness = 0.0f;
    // The flow, lock by lock: the photo's fine strand directions against the strands' (each drawn a
    // pixel wide, its own shade) where both show hair, each pixel weighing the lesser confidence: the
    // mean of cos 2x their angle (1 alike, 0 unrelated) and the share within 20 degrees. Curls in step
    // with the photo's raise both; an even frizz or straight strands over curls lower them.
    double flowAgreement = 0.0, flowAligned = 0.0;
    int flowPixels = 0;
};
// The photo's hair mask at the photo's own size (previewReferenceView's mask over its crop: 1 hair,
// 0 backdrop, skin or outside the crop), rows top to bottom.
std::vector<std::uint8_t> photoHairMask(const ScalpMesh& scalp, const ReferenceView& view, const ReferenceGuideOptions& options = {});
// The depth along the view of a mesh's nearest surface through `camera`, `width` x `height`
// pixels (infinity where it is not).
std::vector<float> meshDepthMap(const ScalpMesh& mesh, const RefCamera& camera, int width, int height);

PhotoComparison compareToPhoto(const ScalpMesh& scalp, const StrandSet& strands, const ReferenceView& view,
                               const ReferenceGuideOptions& options = {});

// ---- Scoring guides against the photos (reprojection) ---------------------------------------------

// How well a 3D polyline (a guide) agrees with the lined-up photos: each photo sees it projected
// through its camera, sampled every `stepPx` pixels; points the head hides from that camera (the
// scalp and occluders' depth) and points out of its frame do not count. Per photo:
// - mask: the share of the samples inside the photo's hair mask;
// - coarse, fine: where they are inside it, the projected tangent against the photo's orientation
//   (the coarse lock-scale flow and the fine strands' field), the pi-periodic angle error e (0-90
//   degrees, sign free: a line has no way) as 1 - e / 90 degrees, each sample weighted by the
//   photo's confidence there (what it says); the confidence-weighted mean errors in degrees too;
// - score: (coarseShare x coarse + the rest x fine) x mask.
// A guide's score: the photos' scores weighted by their samples (photos that see more of it count
// more). Occlusion by other hair is not modelled. guidesFromReference chooses between a lock's
// triangulated centreline and the guide grown at its root by it (the photo the lock was traced in
// left out).
struct GuideScoreOptions {
    float coarseShare = 0.5f;  // the coarse flow's share of the orientation score
    float stepPx = 2.0f;       // samples along the projected guide (working pixels)
};

struct GuidePhotoScore {
    int samples = 0;   // counted: in the frame, not hidden by the head
    int hidden = 0;    // hidden by the head from this camera (not counted)
    float mask = 0.0f;
    float coarse = 0.0f, fine = 0.0f;
    float coarseError = 0.0f, fineError = 0.0f;  // degrees
    float confidence = 0.0f;  // the photo's mean confidence over the samples inside its mask
    float score = 0.0f;
    // How much of the photo's hair it explains: over its samples, +1 a sample along a sure flow, -1
    // across it or outside the hair (0 where the photo says nothing), times the step (working pixels):
    // a long guide that agrees has more than a short one, one that leaves the hair less.
    float support = 0.0f;
};

struct GuideScore {
    std::vector<GuidePhotoScore> photos;  // one a view (as given)
    int views = 0;                        // the views with samples
    float score = 0.0f, orientation = 0.0f, mask = 0.0f, coarse = 0.0f, fine = 0.0f;
    float support = 0.0f;                 // the photos' summed
};

// The views prepared once (masks and orientation fields as guidesFromReference reads them, at the
// working size), then any number of guides scored.
class PhotoScorer {
public:
    PhotoScorer(const ScalpMesh& scalp, const std::vector<ReferenceView>& views, const ReferenceGuideOptions& options = {},
                const GuideScoreOptions& scoring = {});
    ~PhotoScorer();
    PhotoScorer(const PhotoScorer&) = delete;
    PhotoScorer& operator=(const PhotoScorer&) = delete;
    std::size_t viewCount() const;
    GuideScore score(const std::vector<Vec3f>& points) const;
    std::vector<GuideScore> score(const std::vector<std::vector<Vec3f>>& guides) const;  // in parallel

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

const char* referenceSymmetryName(ReferenceSymmetry s);
ReferenceSymmetry referenceSymmetryFromName(const std::string& name);  // none, x, topology, auto; throws

}  // namespace groomlab
