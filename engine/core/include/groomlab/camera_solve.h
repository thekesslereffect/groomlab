// SPDX-License-Identifier: Apache-2.0
#pragma once

// Lining a camera up with a photo: a pinhole camera (rotation, position, focal length) solved
// from points picked on the image and the same points on the mesh (2D-3D correspondences).
//
// The camera model is Maya's: the camera looks down its -Z axis with +Y up and +X to the
// right; the principal point is the image's center, pixels are square, there is no lens
// distortion. Image points are in pixels with the origin at the image's top-left corner, u to
// the right and v down (as image editors and Qt count them).
//
// With a free focal length the solve needs 6 points or more, not all on one plane (a Direct
// Linear Transform gives the first estimate); with the focal length fixed, 4 points are enough
// (any layout but a line). Levenberg-Marquardt then refines the pose (and the focal length)
// to the smallest reprojection error, from the DLT estimate, the caller's guess and a spread
// of starting views around the points, so a bad first guess does not matter.

#include <array>
#include <string>
#include <vector>

namespace groomlab {

using CameraVec3 = std::array<double, 3>;
using CameraMat3 = std::array<std::array<double, 3>, 3>;  // [row][column]

// A camera's pose: `rotation` takes camera axes to world axes (its columns are the camera's
// X, Y and Z axes in world space; the camera looks down -Z), `position` is the eye.
struct CameraPose {
    CameraMat3 rotation{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    CameraVec3 position{0, 0, 0};
};

struct CameraCorrespondence {
    double u = 0.0, v = 0.0;  // image pixels, origin top-left, v down
    CameraVec3 world{0, 0, 0};
};

struct CameraSolveOptions {
    double imageWidth = 0.0;   // pixels
    double imageHeight = 0.0;  // pixels
    double focalPx = 0.0;      // the focal length in pixels: the guess, or the fixed value (0: unknown)
    bool fixFocal = false;     // solve the pose only, keeping focalPx (needs focalPx > 0)
    bool hasInitialPose = false;
    CameraPose initialPose;    // a starting guess (e.g. where the camera is now)
    int maxIterations = 200;   // per Levenberg-Marquardt run
};

struct CameraSolveResult {
    bool ok = false;
    std::string error;          // why not, when !ok
    CameraPose pose;
    double focalPx = 0.0;
    double rmsPx = 0.0;         // root mean square reprojection error, pixels
    std::vector<double> errorsPx;  // per correspondence, pixels
};

// Minimum correspondences: 6 with a free focal length, 4 with it fixed.
int cameraSolveMinimumPoints(bool fixFocal);

CameraSolveResult solveCamera(const std::vector<CameraCorrespondence>& points, const CameraSolveOptions& options);

// Projects a world point with the camera: pixels (origin top-left, v down). False when the
// point is not in front of the camera.
bool projectToImage(const CameraPose& pose, double focalPx, double imageWidth, double imageHeight,
                    const CameraVec3& world, double& u, double& v);

// Focal length in pixels <-> millimeters, for an image `imageWidth` pixels wide spanning a film
// back `apertureInches` wide (Maya's horizontal film aperture).
double focalPxToMm(double focalPx, double imageWidth, double apertureInches);
double focalMmToPx(double focalMm, double imageWidth, double apertureInches);

// Euler angles (degrees) in Maya's xyz rotation order for a rotation matrix (as above: world =
// R * camera, R = Rz * Ry * Rx for xyz order acting on column vectors), and back.
CameraVec3 eulerXYZDegrees(const CameraMat3& rotation);
CameraMat3 rotationFromEulerXYZDegrees(const CameraVec3& degrees);

// How an image plane sits on its camera's film gate (Maya's imagePlane.fit, in the attribute's
// order). ToSize takes the plane's own sizeX and sizeY (inches, the film back's units); the
// others scale the photo's pixels to the gate, keeping their aspect.
enum class ImagePlaneFit { Fill = 0, Best = 1, Horizontal = 2, Vertical = 3, ToSize = 4 };

// The part of the film gate a photo covers, in inches: the film width and height its pixels span.
// `whole`: every pixel shows inside the gate (else the gate crops the photo). `square`: the
// photo's pixels stay square on the gate (else the photo is stretched, as To Size does).
struct PhotoFilmExtent {
    double widthIn = 0.0;
    double heightIn = 0.0;
    bool whole = true;
    bool square = true;
};

// The extent of an imageWidthPx x imageHeightPx photo on a filmWidthIn x filmHeightIn film back
// (inches), fitted as `fit` (sizeXIn and sizeYIn: the plane's size, for ToSize). A photo that
// fills the gate has widthIn = filmWidthIn and heightIn = filmHeightIn; a letterboxed one is
// narrower or shorter. Non-positive sizes give a zero extent.
PhotoFilmExtent photoFilmExtent(double filmWidthIn, double filmHeightIn, ImagePlaneFit fit, double imageWidthPx,
                                double imageHeightPx, double sizeXIn = 0.0, double sizeYIn = 0.0);

// A camera's film back and its image plane as Maya has them (the attributes of those names), for
// filmSetupExtent: what a camera lined up by hand uses for its photo.
struct FilmSetup {
    double filmWidthIn = 0.0, filmHeightIn = 0.0;    // horizontalFilmAperture, verticalFilmAperture
    double imageWidthPx = 0.0, imageHeightPx = 0.0;  // the photo
    // The image plane: fit, sizeX and sizeY (To Size), offsetX and offsetY (inches), rotate
    // (degrees), squeezeCorrection, and the part of the photo it shows (coverage, pixels; a
    // negative coverage: the whole photo).
    ImagePlaneFit fit = ImagePlaneFit::Best;
    double sizeXIn = 0.0, sizeYIn = 0.0;
    double offsetXIn = 0.0, offsetYIn = 0.0, rotateDegrees = 0.0, squeezeCorrection = 1.0;
    double coverageX = -1.0, coverageY = -1.0, coverageOriginX = 0.0, coverageOriginY = 0.0;
    // The camera: lensSqueezeRatio, cameraScale, preScale, postScale, horizontalFilmOffset and
    // verticalFilmOffset (inches), filmTranslateH, filmTranslateV, filmRollValue (degrees).
    double lensSqueezeRatio = 1.0, cameraScale = 1.0, preScale = 1.0, postScale = 1.0;
    double filmOffsetXIn = 0.0, filmOffsetYIn = 0.0, filmTranslateH = 0.0, filmTranslateV = 0.0, filmRollDegrees = 0.0;
};

// The film a photo spans as a camera's own setup puts it (photoFilmExtent), and `why` it cannot be
// used (empty: it can): the gate crops the photo, the plane stretches, squeezes, rotates, moves or
// crops it, or the camera squeezes, scales, offsets, moves or rolls its film. GroomLab maps the
// photo onto a centred, unscaled film only; any of those would line the photo up wrong, so a setup
// with one is refused (the extent then zero).
struct FilmSetupExtent {
    PhotoFilmExtent extent;
    std::string why;
};
FilmSetupExtent filmSetupExtent(const FilmSetup& setup);

}  // namespace groomlab
