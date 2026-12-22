/**
 * @file llviewerVR.h
 * @brief CosyVR: stereo rendering of the viewer into a VR headset.
 *
 * Follows the P373R VR Mod's approach: display() renders the scene once per eye and
 * the finished window image is handed to the headset. Unlike the original, each eye
 * uses the pose and (asymmetric) field of view reported by the runtime.
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * CosyVR Viewer, following the P373R VR Mod's approach. LGPL 2.1, see LICENSE.
 * $/LicenseInfo$
 */

#ifndef LL_LLVIEWERVR_H
#define LL_LLVIEWERVR_H

#include "llframetimer.h"
#include "llcoord.h"
#include "llhandle.h"
#include "llrect.h"
#include "llvrbackend.h"
#include "llvrkeyboard.h"
#include "v3math.h"

#include <boost/signals2/connection.hpp>
#include <future>
#include <vector>

class LLChat;
class LLColor4;
class LLImageRaw;
class LLFloater;
class LLUICtrl;
class LLView;

class LLViewerVR
{
public:
    // display() hook, before the camera is applied: on the first pass of a frame starts the
    // VR frame, then points the viewer camera at the eye about to be rendered.
    void beginEye();

    // display() hook, after the UI is drawn: sends the finished image to the eye.
    // Returns true when display() must render the scene again for the other eye.
    bool endEye();

    // LLViewerCamera hook: tangents of the left/right/up/down half-angles of the eye being
    // rendered, or nullptr when the normal symmetric projection applies.
    const F32* eyeTanFov() const;

    // render_ui() hook: true while an eye is rendered. The flat UI is then left out of the
    // scene image (drawn identically into both eyes it cannot be fused) and shown on a
    // panel in front of the user instead.
    bool rendersEye() const { return mEye >= 0; }

    // LLViewerWindow::cursorIntersect() hook: while the controller points into the world,
    // replaces the mouse ray with the laser, so clicks hit what the laser points at.
    void overridePickRay(LLVector3& start, LLVector3& end, F32 depth) const;

    // LLAgent / LLVOAvatarSelf hook: true while the headset shows the world from the avatar's
    // own eyes. The own avatar is then drawn as in mouselook (no head), without the viewer
    // being in mouselook, which would switch off the UI and the click tools.
    bool firstPerson() const { return mFirstPerson; }

    // LLVOAvatarSelf::updateAttachmentVisibility() hook: whatever called it, the attachments
    // are now set for this (firstPerson() at the time), so applyInput() knows when to set them again.
    void attachmentsSet(bool first_person) { mAttachmentsFirstPerson = first_person; }

    // LLNotificationManager::onChat() hook: nearby chat came in. While the panel is hidden,
    // a message from someone else lights a dot in view (instant messages are seen directly).
    void noteChat(const LLChat& chat);

    // Y button and the CosyVR menu: saves what the right eye sees, the panel and keyboard
    // included, as a PNG in Pictures\CosyVR.
    void requestScreenshot(bool by_wrist = false); // by the wrist menu's button, which leaves that menu out

    // The settings window's "measure my height": the user's height from how high the eyes
    // are above the floor while standing. False when VR is off or the runtime knows no floor.
    bool measureHeight(F32& body_height);

    void shutdown();

    void settingsOpened(LLFloater* settings); // the CosyVR settings window, see showSettings()
private:
    void updateEnabled();
    void setEyeCamera();
    LLVector3 toAgent(const LLVector3& local) const;
    void updatePointer();
    void updateLeftPointer();
    bool hitPanel(const float pos[3], const float dir[3], S32& x, S32& y, F32& distance) const;
    static bool hitQuad(const float centre[3], const float rot[4], F32 width, F32 height, S32 image_width, S32 image_height,
                        const float pos[3], const float dir[3], S32& x, S32& y, F32& distance);
    bool pointAtKeyboard(S32 hand, const float pos[3], const float dir[3], F32& length);
    void updateKeyboard();
    F32 placeKeyboard(const LLView* window);
    F32 keyboardPlace(const LLView* window, const float centre[3], const float rot[4], float keyboard_centre[3], float keyboard_rot[4],
                      F32& raise) const;
    void clearKeyboard(const LLView* window, F32 most);
    F32 clearance(const LLView* window, const float centre[3], const float rot[4], F32 most, float keyboard_centre[3],
                  const float keyboard_rot[4], F32& lift, F32& heading) const;
    void rollKeyboard(const LLView* window);
    void followKeyboard();
    void liftPanel();
    void startZoom();
    void pressKeyboard(S32 hand);
    void releaseKeyboard(S32 hand);
    void showChat();
    void placePanel(const LLView* around);
    void windowOffset(const LLView* window, F32& dx, F32& dy) const;
    bool startTitleDrag(LLView* title);
    bool gazePoint(S32& x, S32& y) const;
    void noteMessage(const LLUUID& from);
    bool chatInSight() const;
    void drawLaser(const LLVector3& start, const LLVector3& dir, F32 length);
    void updateVignette(F32 yaw);
    void drawVignette();
    void drawBlink();
    void blink();
    void buzz(S32 hand, F32 amplitude, F32 seconds);
    void recenter();
    void followPanel();
    void updateArc(const float pos[3], const float dir[3]);
    void drawArc();
    void drawControllers();
    void updateWrist();
    bool pointAtWrist(const float pos[3], const float dir[3], F32& length);
    void pressWrist();
    void applyGraphics(bool in_vr);
    F32 panelRadius() const; // the panel is bent round the eyes at this radius, or flat: 0
    static bool hitCylinder(const float centre[3], const float rot[4], F32 width, F32 height, F32 radius, S32 image_width,
                            S32 image_height, const float pos[3], const float dir[3], S32& x, S32& y, F32& distance);
    static void checkCurve();
    // A screenshot's quad layers: their image and where they were.
    struct ShotLayer
    {
        std::vector<unsigned char> rgba; // premultiplied, bottom row first
        int width = 0, height = 0;
        float centre[3] = {}, rot[4] = {};
        F32 width_m = 0.f, height_m = 0.f;
        F32 radius = 0.f; // bent round the eyes, see LLVRBackend::endUI()
    };
    void drawPanel(ShotLayer* shot);
    void drawChatOnly();
    void updatePopped();
    void popUp(LLFloater* floater);
    bool isPopped(const LLFloater* floater) const;
    LLFloater* poppedAnchor() const;
    void arrangePopped();
    void moveShown(LLFloater* floater, S32 x, S32 y);
    LLCoordGL placeOf(const LLFloater* window) const;
    void madeRoom(LLFloater* window, const LLCoordGL& from, bool alone, const std::vector<LLFloater*>& others);
    void giveRoomBack(const LLFloater* anchor);
    void centrePopped();
    void putBeside(LLFloater* chat, const std::vector<LLFloater*>& windows);
    void centreChat();
    void bringUpPanel();
    void resetPanelSize();
    bool panelShown() const { return mPanelVisible || mMenuOnly || !mPopped.empty(); }
    void drawKeyboard(ShotLayer* shot);
    void drawWrist(ShotLayer* shot);
    // The wrist menu's clock, as the desktop's cannot be seen: the date (without the weekday)
    // in CosyVR's language, and the time as the user's Windows writes it.
    static std::string clockText();
    void showSettings();
    void takeScreenshot();
    void saveScreenshot(LLImageRaw* image, ShotLayer panel, ShotLayer keyboard, ShotLayer wrist);
    void drawMessageDot(F32 aside, const LLColor4& colour);
    void applyInput();
    static void onIdle(void* self);

    LLVRBackend mBackend;
    LLVREye mEyes[2];
    S32 mEye = -1;            // eye being rendered; -1 = ordinary single-view rendering
    bool mSecondPass = false; // endEye() asked display() to go round again

    // Controllers: read while rendering, acted on from the next idle() like other input.
    LLVRInput mInput;
    bool mInputFresh = false;   // mInput was read this frame and not yet acted on
    bool mPanelVisible = false; // the menu button steps through all of it, chat only, and hidden
    bool mChatOnly = false;
    bool mMenuOnly = false;     // panel hidden, but a context menu opened by the right grip is shown alone
    std::vector<LLRect> mPanelKeep; // with chat only: what is left of the panel, window pixels
    // Windows shown on top of what the panel mode shows (see updatePopped()), until they close.
    std::vector<LLHandle<LLFloater>> mPopped;
    // Windows moved on the panel to make room for `others`: their bottom left corners before
    // and after. `alone`: the panel was turned along (moveShown()). See giveRoomBack().
    struct MadeRoom { LLHandle<LLFloater> window; LLCoordGL from, to; bool alone; std::vector<LLHandle<LLFloater>> others; };
    std::vector<MadeRoom> mMadeRoom;
    // The conversation window went to the panel's middle this VR session (centreChat()): from
    // where on the desktop, to where.
    bool mChatCentred = false;
    LLHandle<LLFloater> mChatCentredWindow;
    LLCoordGL mChatDesktop, mChatMiddle;
    std::vector<const LLFloater*> mShownBefore; // last frame's open windows, only compared
    const void* mFocusBefore = nullptr;         // and the keyboard focus
    LLFrameTimer mPressTimer;                   // since the last press, but on the keyboard
    bool mUnread = false;       // a message came in with no conversation window in sight, see chatInSight()
    boost::signals2::connection mIMConnection;
    boost::signals2::connection mOfferConnection; // offers from people, see updateEnabled()
    bool mLaserValid = false;   // right hand is tracked: the laser is drawn and steers world picks
    bool mPanelHit = false;     // the laser points at the UI panel
    LLVector3 mLaserStart, mLaserDir; // agent coordinates
    F32 mLaserLength = 0.f;
    S32 mPointerX = 0, mPointerY = 0; // where the laser meets the panel: window pixels, origin bottom left
    bool mWorldHit = false;     // the laser lands on an object or avatar, at mWorldHitPos
    LLVector3 mWorldHitPos;
    // Hand poses steadied against tremor (see steady()), in tracking space.
    struct SteadyPose { bool valid = false; float pos[3]; float dir[3]; F32 speed = 0.f; };
    SteadyPose mSteady, mLeftSteady;
    static void steady(SteadyPose& s, const float pos[3], const float rot[4], F32 dt);
    static void checkSteady();
    static void checkPlacement();
    // Left laser: only while the on-screen keyboard is shown, so both hands can type.
    bool mLeftLaserValid = false, mLeftPanelHit = false;
    LLVector3 mLeftLaserStart, mLeftLaserDir;
    F32 mLeftLaserLength = 0.f;
    S32 mLeftPointerX = 0, mLeftPointerY = 0;
    bool mMenuDown = false, mTriggerDown = false, mGripDown = false, mZoomDown = false, mTurned = false;
    bool mTalkDown = false;     // B held: push to talk
    bool mRunning = false;      // the left stick is pushed all the way: running
    LLFrameTimer mRunTimer;     // since it was pushed all the way
    bool mMenuPlaced = true;    // the context menu the right grip opened on the world was put where the eyes look, or needs not be
    bool mTriggerClosedMenu = false; // the trigger press only closed an open menu; its release goes nowhere either
    // With only the chat or the popped windows shown, a window's title bar dragged by the
    // trigger carries the panel round the eyes (see startTitleDrag()): offsets of the window
    // from the laser's point, as seen from the eyes, its distance, and its middle on the panel.
    bool mTitleDrag = false;
    F32 mTitleDragHeading = 0.f, mTitleDragPitch = 0.f, mTitleDragAlong = 0.f, mTitleDragDistance = 1.f;
    F32 mTitleDragX = 0.f, mTitleDragY = 0.f;
    bool mSnapped = false;      // a snap turn this frame, which the vignette leaves out
    LLFrameTimer mRecenterTimer; // X held for this long
    bool mRecentered = false;    // and that recentred, once per hold
    bool mOwnZoom = false;       // the zoom camera is CosyVR's own, not a script's (see beginEye())
    bool mZoomLeaving = false;   // the left stick's push ended that zoom: no walking until it is let go
    F32 mBlink = 0.f;            // how dark the view is, 1 black: fading back in after a jump
    bool mGraphicsApplied = false; // the lighter VR graphics are in effect, see applyGraphics()
    // What the lasers were on last frame, for the tick as they move onto a key or a control.
    LLVRKeyboard::Hit mHoverKey[2];
    const void* mHoverView = nullptr; // a button or menu item of the panel
    S32 mHoverWrist = -1;
    // Teleport arc (A held): where it flies, agent coordinates, and where it lands if it may.
    std::vector<LLVector3> mArc;
    bool mArcAiming = false, mArcValid = false, mTeleportDown = false;
    LLVector3 mArcTarget, mArcNormal;
    // Wrist menu: a small quad over the other hand when its face is turned to the eyes.
    bool mWristShown = false, mTriggerOnWrist = false;
    S32 mWristItem = -1;        // item under the laser, or -1
    S32 mWristX = 0, mWristY = 0;
    float mWristCentre[3] = {}, mWristRot[4] = { 0.f, 0.f, 0.f, 1.f };
    bool mPanelFollowing = false; // the panel glides back in front of the eyes (CosyVRPanelFollow)
    bool mTriggerOnPanel = false, mGripOnPanel = false, mGripOnKeyboard = false; // where the press went; its release follows
    bool mTriggerOnKeyboard = false, mZoomOnKeyboard = false;
    bool mZoomStarted = false;  // the left trigger was held long enough to zoom
    LLFrameTimer mZoomTimer;
    F32 mZoomYawOffset = 0.f; // tracking space heading relative to the zoomed camera's, see applyInput()
    LLFrameTimer mClickTimer;   // since the last trigger press on the panel, for double clicks
    S32 mClickX = 0, mClickY = 0;
    bool mUpHeld = false, mFlyTried = false; // right stick pushed up, and flying already asked for
    LLFrameTimer mUpTimer;

    // The UI panel: a rectangle in tracking space, put square on to the line of sight as it
    // shows (see placePanel()) and moved by hand (hold the left grip: it follows the laser).
    float mPanelCentre[3] = { 0.f, -0.1f, -1.2f };
    F32 mPanelDistance = 1.2f;                   // metres from the eyes
    float mPanelRot[4] = { 0.f, 0.f, 0.f, 1.f }; // quaternion x, y, z, w; identity faces +Z
    F32 mPanelWidth = 1.8f;                      // metres; the height follows the window's aspect ratio
    bool mGrabbing = false;
    F32 mGrabDistance = 1.5f;
    LLFrameTimer mGrabTimer;  // left grip held for this long
    bool mGrabLong = false;   // and long enough to take the panel
    // How far the panel is turned up for the window typed in to clear the keyboard, how far it
    // is to be, and round what: see liftPanel().
    F32 mLift = 0.f, mLiftTo = 0.f, mLiftHeading = 0.f; // radians
    float mLiftEyes[3] = {};

    // On-screen keyboard: a quad of its own in tracking space while a text field has the
    // keyboard focus. Hands are 0 right, 1 left.
    LLVRKeyboard mKeyboard;
    bool mKeyboardShown = false;
    bool mKeyboardWanted = false; // a text field was pressed, see updateKeyboard()
    LLHandle<LLUICtrl> mKeyboardField; // the one it was last up for
    LLHandle<LLView> mKeyboardWindow;  // and the window it came up under
    F32 mKeyboardAhead = 0.5f; // metres from the eyes where it appears
    F32 mKeyboardBelow = 0.f;  // radians below their level, as last dropped; 0: its usual height
    F32 mKeyboardRaise = 0.f;  // radians it went up for a window above the eyes' level, see placeKeyboard()
    float mKeyboardCentre[3] = { 0.f, -0.3f, -0.5f };
    float mKeyboardRot[4] = { 0.f, 0.f, 0.f, 1.f };
    // Coming along with the panel, and settling where the window clears it: see followKeyboard().
    enum { GLIDE_NONE, GLIDE_START, GLIDE_FOLLOW, GLIDE_SETTLE } mKeyboardGlide = GLIDE_NONE;
    float mKeyboardToCentre[3] = {}, mKeyboardToRot[4] = { 0.f, 0.f, 0.f, 1.f };
    F32 mKeyboardOffset[6] = {}; // from there, as poseOf() has it
    F32 mKeyboardWidth = 0.55f;
    LLVRKeyboard::Hit mKeyboardHit[2]; // what each laser is on
    S32 mKeyboardX[2] = {}, mKeyboardY[2] = {}; // and where, keyboard image pixels
    S32 mDragHand = -1;       // hand moving the keyboard by its handle
    F32 mDragDistance = 0.5f;
    S32 mRepeatHand = -1;     // hand holding down a repeating key
    LLVRKeyboard::Hit mRepeatHit;
    LLFrameTimer mRepeatTimer;
    F32 mRepeatNext = 0.f;

    bool mShotPending = false, mShotDown = false;
    bool mShotByWrist = false;   // asked for by the wrist menu's button: without that menu
    bool mShotWanted = false;    // this frame's panel and keyboard are kept, the eye is rendered at the next idle
    bool mShotRendering = false; // display() is rendering that eye, see takeScreenshot()
    ShotLayer mShotPanel, mShotKeyboard, mShotWrist;
    std::future<std::pair<bool, std::string>> mShotSaving; // written on a worker thread: saved, and where

    bool mFirstPerson = false;            // this frame is seen from the avatar's eyes
    bool mAttachmentsFirstPerson = false; // what the attachments' visibility was last set for

    // Viewer camera as the agent camera left it this frame: the VR tracking origin.
    LLVector3 mBaseOrigin, mBaseAt, mBaseLeft, mBaseUp;
    F32 mBaseYawCos = 1.f, mBaseYawSin = 0.f;
    F32 mYawOffset = 0.f; // tracking space heading relative to the avatar's, see applyInput()

    // Comfort vignette (see updateVignette()): how far it has closed in, 0 open to 1 at its
    // setting's size, and last frame's view, which it compares against.
    F32 mVignette = 0.f;
    F32 mVignetteHeld = 0.f, mVignetteHeldFor = 0.f; // see holdPeak()
    bool mMotionValid = false, mMotionFirstPerson = false;
    LLVector3 mMotionOrigin, mMotionAvatar;
    F32 mMotionYaw = 0.f;
    F32 mMotionSpeed = 0.f; // the avatar's, m/s, see isJump()
    LLFrameTimer mMotionTimer;
};

extern LLViewerVR gVR;

#endif
