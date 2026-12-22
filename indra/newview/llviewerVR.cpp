/**
 * @file llviewerVR.cpp
 * @brief CosyVR: stereo rendering of the viewer into a VR headset.
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * CosyVR Viewer, following the P373R VR Mod's approach. LGPL 2.1, see LICENSE.
 * $/LicenseInfo$
 */

#include "llviewerprecompiledheaders.h"

#include "llviewerVR.h"

#include "llagent.h"
#include "llagentcamera.h"
#include "llappviewer.h"
#include "llbutton.h"
#include "llcallbacklist.h"
#include "llchat.h"
#include "lldraghandle.h"
#include "llfocusmgr.h"
#include "llfloater.h"
#include "llfloaterreg.h"
#include "llfontgl.h"
#include "llgl.h"
#include "llimagepng.h"
#include "llimview.h"
#include "llglstates.h"
#include "llkeyboard.h"
#include "llmenugl.h"
#include "llnotifications.h"
#include "llnotificationsutil.h"
#include "llpopupview.h"
#include "llrootview.h"
#include "llrender.h"
#include "llrender2dutils.h"
#include "lltoast.h"
#include "lltoastalertpanel.h"
#include "lltoastnotifypanel.h"
#include "lltoastscriptquestion.h"
#include "llpanelgenerictip.h"
#include "llprogressview.h"
#include "llscriptfloater.h"
#include "lltoolpie.h"
#include "llviewerobjectlist.h"
#include "lltool.h"
#include "lltoolmgr.h"
#include "lluictrl.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llviewermenu.h"
#include "llviewerobject.h"
#include "llviewershadermgr.h"
#include "llviewertexture.h"
#include "llviewerwindow.h"
#include "llvoiceclient.h"
#include "llvrlanguage.h"
#include "llvoavatarself.h"
#include "llwindow.h"
#include "llworld.h"
#include "fschathistory.h"
#include "piemenu.h"
#include "pipeline.h"
#include "rlvactions.h"

#include "llfile.h"
#include "llwin32headers.h"

#include <ctime>
#include <memory>
#include <shlobj.h>

extern bool gCubeSnapshot;
extern bool gGLCoverageAlpha; // llrender.cpp
void render_hud_attachments(); // llviewerdisplay.cpp

LLViewerVR gVR;

namespace
{
    // A controller's model, made from Meta's controller art by
    // scripts/cosyvr/convert_controller_models.py into the user settings folder (the models are
    // Meta's and not part of CosyVR). Metres in the frame of the aim pose (x right, y up, -z
    // along the laser), triangles counter-clockwise seen from outside. Without one, a box.
    struct ControllerModel
    {
        std::vector<LLVector3> positions, normals;
        std::vector<LLVector2> uvs;
        std::vector<U32> indices;
        LLPointer<LLViewerTexture> texture; // grey without it
    };
    // By the physical hand, right and left; loaded on first use, freed as VR shuts down (not
    // at exit, when GL is gone). nullptr until tried; empty when there is none.
    ControllerModel* sControllerModels[2] = { nullptr, nullptr };
    const char* const CONTROLLER_SIDES[2] = { "right", "left" };

    ControllerModel* loadControllerModel(S32 side)
    {
        ControllerModel* model = new ControllerModel;
        const std::string name = CONTROLLER_SIDES[side];
        // The installer ships the models in app_settings (LAUNCH.md K7); a user's own conversion wins.
        std::string dir = gDirUtilp->getExpandedFilename(LL_PATH_USER_SETTINGS, "vr_controllers");
        if (!gDirUtilp->fileExists(gDirUtilp->add(dir, name + ".mesh")))
        {
            dir = gDirUtilp->getExpandedFilename(LL_PATH_APP_SETTINGS, "vr_controllers");
        }
        const std::string path = gDirUtilp->add(dir, name + ".mesh");
        llifstream file(path.c_str());
        if (!file.is_open())
        {
            LL_INFOS("VR") << "No controller model " << path << ", drawing boxes" << LL_ENDL;
            return model;
        }
        std::string magic, word;
        S32 version = 0, vertex_count = 0, triangle_count = 0;
        bool ok = (file >> magic >> version >> word >> vertex_count) && magic == "cosyvr_controller" && version == 1
                  && word == "vertices" && vertex_count > 0 && vertex_count < 200000;
        for (S32 i = 0; ok && i < vertex_count; ++i)
        {
            LLVector3 position, normal;
            LLVector2 uv;
            ok = (bool)(file >> position.mV[VX] >> position.mV[VY] >> position.mV[VZ] >> normal.mV[VX] >> normal.mV[VY]
                             >> normal.mV[VZ] >> uv.mV[VX] >> uv.mV[VY]);
            model->positions.push_back(position);
            model->normals.push_back(normal);
            model->uvs.push_back(uv);
        }
        ok = ok && (file >> word >> triangle_count) && word == "triangles" && triangle_count > 0 && triangle_count < 400000;
        for (S32 i = 0; ok && i < 3 * triangle_count; ++i)
        {
            U32 index = 0;
            ok = (file >> index) && index < (U32)vertex_count;
            model->indices.push_back(index);
        }
        if (!ok)
        {
            LL_WARNS("VR") << "Controller model " << path << " is damaged; convert it again. Drawing boxes" << LL_ENDL;
            *model = ControllerModel();
            return model;
        }
        LLPointer<LLImagePNG> png = new LLImagePNG;
        LLPointer<LLImageRaw> raw = new LLImageRaw;
        if (png->load(gDirUtilp->add(dir, name + ".png")) && png->decode(raw, 0.f))
        {
            if (raw->getWidth() > 1024 || raw->getHeight() > 1024)
            {
                raw->scale(llmin(raw->getWidth(), 1024), llmin(raw->getHeight(), 1024));
            }
            model->texture = LLViewerTextureManager::getLocalTexture(raw.get(), true);
        }
        LL_INFOS("VR") << "Controller model " << name << ": " << vertex_count << " vertices, " << triangle_count
                       << " triangles, " << (model->texture ? "textured" : "no texture") << LL_ENDL;
        return model;
    }

    // Rotates a vector by a quaternion (x, y, z, w).
    void rotate(const float q[4], const float v[3], float out[3])
    {
        // out = v + 2 * cross(q.xyz, cross(q.xyz, v) + q.w * v)
        const float tx = q[1] * v[2] - q[2] * v[1] + q[3] * v[0];
        const float ty = q[2] * v[0] - q[0] * v[2] + q[3] * v[1];
        const float tz = q[0] * v[1] - q[1] * v[0] + q[3] * v[2];
        out[0] = v[0] + 2.f * (q[1] * tz - q[2] * ty);
        out[1] = v[1] + 2.f * (q[2] * tx - q[0] * tz);
        out[2] = v[2] + 2.f * (q[0] * ty - q[1] * tx);
    }

    // Tracking space (+Y up, -Z forward, +X right) to the viewer's camera-local frame
    // (+X forward, +Y left, +Z up).
    LLVector3 trackingToLocal(const float v[3])
    {
        return LLVector3(-v[2], -v[0], v[1]);
    }

    // Orientation (quaternion x, y, z, w) of a panel whose face, its +Z, looks back along
    // dir: yaw about +Y, then pitch, so the panel never rolls.
    void facing(const float dir[3], float out[4])
    {
        const F32 yaw = atan2f(-dir[0], -dir[2]);
        const F32 pitch = asinf(llclamp(dir[1], -1.f, 1.f));
        const F32 sy = sinf(yaw / 2.f), cy = cosf(yaw / 2.f);
        const F32 sp = sinf(pitch / 2.f), cp = cosf(pitch / 2.f);
        out[0] = cy * sp;
        out[1] = sy * cp;
        out[2] = -sy * sp;
        out[3] = cy * cp;
    }

    // The point `dx`, `dy` metres from a panel's middle, right and up along its face (along
    // the arc when it is bent round `radius`, as hitCylinder() has it; flat for 0).
    void panelPoint(const float centre[3], const float rot[4], F32 radius, F32 dx, F32 dy, float out[3])
    {
        const F32 a = radius > 0.f ? dx / radius : 0.f;
        const float local[3] = { radius > 0.f ? radius * sinf(a) : dx, dy, radius > 0.f ? radius * (1.f - cosf(a)) : 0.f };
        rotate(rot, local, out);
        for (S32 i = 0; i < 3; ++i)
        {
            out[i] += centre[i];
        }
    }

    // Puts a quad `distance` metres along `look` (a unit vector) from the eyes (tracking
    // space), with the point `dx`, `dy` metres from its middle (see panelPoint()) on that
    // line and square on to it. Bent round `radius`, the quad is also turned about its own up
    // axis by the arc's angle to that point: placed flat and then bent, a window off the
    // middle was turned aside by that angle (pie menus and dialogs seen at a slant).
    void placeAlong(const float eyes[3], const float look[3], F32 distance, F32 dx, F32 dy, float centre[3], float rot[4],
                    F32 radius = 0.f)
    {
        facing(look, rot);
        if (radius > 0.f)
        {
            const F32 s = sinf(dx / radius / 2.f), c = cosf(dx / radius / 2.f); // rot = rot * (turn about +Y)
            const float a[4] = { rot[0], rot[1], rot[2], rot[3] };
            rot[0] = a[0] * c - a[2] * s;
            rot[1] = a[3] * s + a[1] * c;
            rot[2] = a[0] * s + a[2] * c;
            rot[3] = a[3] * c - a[1] * s;
        }
        const float ORIGIN[3] = { 0.f, 0.f, 0.f };
        float offset[3];
        panelPoint(ORIGIN, rot, radius, dx, dy, offset);
        for (S32 i = 0; i < 3; ++i)
        {
            centre[i] = eyes[i] + look[i] * distance - offset[i];
        }
    }

    // The same along the line of sight.
    void placeAhead(const float eyes[3], const float eye_rot[4], F32 distance, F32 dx, F32 dy, float centre[3], float rot[4],
                    F32 radius = 0.f)
    {
        const float FORWARD[3] = { 0.f, 0.f, -1.f };
        float look[3];
        rotate(eye_rot, FORWARD, look);
        placeAlong(eyes, look, distance, dx, dy, centre, rot, radius);
    }

    // Heading and pitch of a direction in tracking space (not necessarily a unit vector), and back.
    F32 headingOf(const float v[3]) { return atan2f(-v[0], -v[2]); }
    F32 pitchOf(const float v[3]) { return atan2f(v[1], sqrtf(v[0] * v[0] + v[2] * v[2])); }
    void direction(F32 heading, F32 pitch, float out[3])
    {
        out[0] = -sinf(heading) * cosf(pitch);
        out[1] = sinf(pitch);
        out[2] = -cosf(heading) * cosf(pitch);
    }

    // The on-screen keyboard comes up low in front, where seated hands type without lifting
    // the arms: under the middle of the window being typed in (its heading only; the head's
    // heading put it off to one side or the other, Sinan), this far below the eyes' level,
    // square on to the eyes, so it leans back like a laptop's keyboard.
    const F32 KEYBOARD_BELOW = 40.f * DEG_TO_RAD;
    // From there it goes this many of its own heights up its slope (Sinan: at 2 it covered the
    // chat and the arms left the armrests, at 1 it sat half a height low), stays as far from the eyes as
    // it was last dropped (CosyVRKeyboardReach; a fixed step nearer on top of that brought it
    // back nearer than dropped), turned to face them, and leans back only this far from
    // upright (Sinan: some 75 degrees off the floor).
    const F32 KEYBOARD_RAISE = 1.5f;
    const F32 KEYBOARD_LEAN = 15.f * DEG_TO_RAD;

    // A notice that shows over a hidden panel or the chat alone, asked for or not: an alert or
    // tip from the grid (a teleport refused as too short, being ejected) or a question from an
    // object (an attach request). Not a chat or IM bubble, a friend coming online, a group notice.
    bool isNotice(const LLNotificationsUI::LLToast* toast)
    {
        const LLPanel* panel = toast->getPanel();
        return dynamic_cast<const LLToastAlertPanel*>(panel) || dynamic_cast<const LLToastNotifyPanel*>(panel)
               || dynamic_cast<const LLToastScriptQuestion*>(panel) || dynamic_cast<const LLPanelGenericTip*>(panel);
    }

    // Whether a script dialog (or an object's gift) comes from the object last clicked or
    // touched, its link set included. A shop's greeter calling out to whoever arrives does not,
    // even within POP_AFTER_PRESS of a press.
    bool fromTouched(LLScriptFloater* dialog)
    {
        LLNotificationPtr notification = LLNotifications::instance().find(dialog->getNotificationId());
        LLViewerObject* from = notification ? gObjectList.findObject(notification->getPayload()["object_id"].asUUID()) : nullptr;
        LLViewerObject* touched = LLToolPie::getInstance()->getPick().getObject().get();
        return from && touched && from->getRootEdit() == touched->getRootEdit();
    }

    // What a press just sent to the UI landed on, told by what took the mouse: a field that
    // takes text, a window's title bar, or something else; or what text is copied with: a
    // conversation's history, or an item of the text fields' own menu (cut, copy, paste), which
    // is still open as items act on the release. Not by the views at the point:
    // there, full-window views that let the mouse through are in front of the windows, and
    // no press was ever found on a text field or a title bar (v0.6.2: no keyboard at all).
    enum class Pressed { TEXT, TITLE, COPYING, OTHER };
    Pressed pressedOn(LLView** title)
    {
        LLMouseHandler* captor = gFocusMgr.getMouseCapture();
        if (LLDragHandle* handle = dynamic_cast<LLDragHandle*>(captor))
        {
            *title = handle;
            return Pressed::TITLE;
        }
        const LLView* menu = gMenuHolder->getVisibleMenu();
        if ((menu && menu->getName() == "Text editor context menu") // menu_text_editor.xml
            || dynamic_cast<FSChatHistory*>(captor))
        {
            return Pressed::COPYING;
        }
        const LLUICtrl* ctrl = dynamic_cast<LLUICtrl*>(captor);
        return ctrl && ctrl->acceptsTextInput() ? Pressed::TEXT : Pressed::OTHER;
    }

    // While the left grip holds the panel, the right stick moves it along the laser and
    // resizes it, within these limits (metres).
    // shortcut: the panel's place and size are forgotten when the viewer closes; make them
    // settings when setting them up every session annoys.
    const F32 PANEL_NEAR = 0.3f, PANEL_FAR = 5.f;
    const F32 PANEL_NARROW = 0.4f, PANEL_WIDE = 4.f;
    const F32 PANEL_RATE = 1.5f; // e-foldings per second at full stick

    // The on-screen keyboard's quad: limits of its width in metres. Its width and how far
    // ahead of the eyes it appears (see updateKeyboard()) are kept in settings.
    const F32 KEYBOARD_NARROW = 0.25f, KEYBOARD_WIDE = 1.5f;
    const F32 KEY_REPEAT_DELAY = 0.5f, KEY_REPEAT_INTERVAL = 0.07f; // seconds, for backspace held down

    // What "chat only" keeps of the panel: Firestorm's conversation windows, docked or torn off.
    const char* const CHAT_FLOATERS[] = { "fs_im_container", "fs_nearby_chat", "fs_impanel" };
    bool isChatFloater(LLFloater* floater)
    {
        return std::any_of(std::begin(CHAT_FLOATERS), std::end(CHAT_FLOATERS),
                           [&](const char* name) { return floater->getInstanceName() == name; });
    }
    // Seconds after a press (on the panel or on something in the world) in which a window
    // that opens counts as asked for, see updatePopped(). A script dialog comes back from
    // the region a moment after the touch.
    const F32 POP_AFTER_PRESS = 5.f;
    const F32 MESSAGE_DOT_RADIUS = 0.012f; // metres, a metre ahead

    const F32 SMOOTH_TURN_FASTEST = 240.f * DEG_TO_RAD; // the fastest CosyVRSmoothTurnSpeed, radians per second
    const F32 STICK_ON = 0.6f;       // a thumbstick counts as pushed beyond this
    // The left stick walks pushed past WALK_ON, and runs held all the way for RUN_HOLD seconds:
    // at 0.9 without a wait a slight push already ran.
    const F32 WALK_ON = 0.4f, RUN_ON = 0.95f, RUN_HOLD = 0.3f;
    const F32 RECENTER_HOLD = 0.8f;  // seconds X is held to recentre
    const F32 BLINK_TIME = 0.2f;     // seconds the view takes to come back from black after a jump
    const F32 TICK_STRENGTH = 0.12f, TICK_TIME = 0.012f;   // vibration as a laser moves onto a key or a button
    const F32 PRESS_STRENGTH = 0.35f, PRESS_TIME = 0.025f; // and as one is pressed
    const F32 EYES_BELOW_TOP = 0.11f; // metres from the eyes to the top of the head: height = eye height + this
    // On a seat the height slider moves the eyes by this share of the user's height minus the
    // avatar's: the range Sinan found right (9.12, 1.5 times the upper body's proportion).
    const F32 SEATED_HEIGHT_SHARE = 0.5f;
    // Teleport arc: thrown from the hand along the laser, falling like a ball, in steps.
    // Some 27 metres on level ground (2.5 times the first arc's): many places send a short
    // teleport to their landing point.
    const F32 ARC_SPEED = 15.8f, ARC_GRAVITY = 9.8f; // m/s, m/s^2
    const F32 ARC_STEP = 0.05f;   // seconds of flight per step
    const S32 ARC_STEPS = 80;
    const F32 ARC_FLAT = 0.7f;    // a surface is stood on when its normal is this close to straight up
    const F32 ARC_RING = 0.35f;   // metres, the landing ring
    // Wrist menu: an image of 2 x 3 buttons under a clock, over the other hand, while its face is turned to the eyes.
    const S32 WRIST_KEYS = 360, WRIST_CLOCK = 44;                         // image pixels, the buttons' height and the clock's
    const S32 WRIST_WIDTH = 480, WRIST_HEIGHT = WRIST_KEYS + WRIST_CLOCK;
    const F32 WRIST_SIZE = 0.15f;                     // metres wide
    // (Sinan: at 35 degrees and 0.55 it came up as the hand rested; it should take a lift.)
    const F32 WRIST_SEEN = 25.f * DEG_TO_RAD, WRIST_KEPT = 50.f * DEG_TO_RAD; // off the line of sight to show it, and to keep it
    const F32 WRIST_FACING = 0.65f, WRIST_STILL_FACING = 0.25f; // how squarely its face is turned to the eyes, the same two
    const F32 WRIST_REACH = 0.8f;                     // metres from the eyes
    const S32 WRIST_ITEMS = 6;
    const char* const WRIST_TEXTS[WRIST_ITEMS] = { "wrist_panel", "wrist_chat", "wrist_settings", "wrist_screenshot", "wrist_recenter", "wrist_fly" };
    LLRect wristItemRect(S32 item) // image pixels, two columns, from the top
    {
        const S32 w = WRIST_WIDTH / 2, h = WRIST_KEYS / 3, col = item % 2, row = item / 2;
        return LLRect(col * w + 8, WRIST_KEYS - row * h - 8, (col + 1) * w - 8, WRIST_KEYS - (row + 1) * h + 8);
    }
    // Text in the middle of a part of the wrist menu's image.
    void wristText(const std::string& utf8, const LLRect& r)
    {
        const LLWString text = utf8str_to_wstring(utf8);
        const LLFontGL* font = LLFontGL::getFontSansSerifHuge();
        if (font && font->getWidthF32(text.c_str()) * LLFontGL::sScaleX > r.getWidth() - 12.f)
        {
            font = LLFontGL::getFontSansSerif(); // a long word in some languages
        }
        if (font)
        {
            // Fonts take UI units, which the UI scale turns into pixels.
            font->render(text, 0, r.getCenterX() / LLFontGL::sScaleX, r.getCenterY() / LLFontGL::sScaleY,
                         LLColor4(0.93f, 0.94f, 0.96f, 1.f), LLFontGL::HCENTER, LLFontGL::VCENTER);
        }
    }

    // Windows' long date pattern ("dddd, MMMM d, yyyy") without the weekday.
    std::wstring withoutWeekday(std::wstring pattern)
    {
        const size_t at = pattern.find(L"dddd");
        if (at != std::wstring::npos)
        {
            pattern.erase(at, 4);
            const size_t next = pattern.find_first_not_of(L" ,", at);
            if (next == std::wstring::npos) // it was the last: what led to it goes too
            {
                pattern.erase(pattern.find_last_not_of(L" ,") + 1);
            }
            else
            {
                pattern.erase(at, next - at);
            }
        }
        return pattern;
    }
    // CosyVRPanelFollow: the panel glides back once the eyes are this far off it, until it is this near.
    // The whole panel: no sooner than this far past its own edge, so its edges and corners can
    // be looked at however near and wide it is (it followed the eyes onto its top menus).
    const F32 PANEL_FOLLOW_AWAY = 40.f * DEG_TO_RAD, PANEL_FOLLOW_NEAR = 3.f * DEG_TO_RAD;
    const F32 PANEL_FOLLOW_PAST_EDGE = 10.f * DEG_TO_RAD;
    const F32 PANEL_FOLLOW_RATE = 1.f; // Hz

    F32 snapTurn()
    {
        static LLCachedControl<S32> degrees(gSavedSettings, "CosyVRSnapAngle", 30);
        return llclamp((S32)degrees, 5, 180) * DEG_TO_RAD;
    }

    F32 smoothTurnRate() // at full stick
    {
        static LLCachedControl<F32> degrees(gSavedSettings, "CosyVRSmoothTurnSpeed", 120.f);
        return llclamp((F32)degrees * DEG_TO_RAD, 10.f * DEG_TO_RAD, SMOOTH_TURN_FASTEST);
    }

    // CosyVRLeftHanded: the left hand points and clicks, the right one walks; the menu button,
    // which only the left controller has, stays.
    void swapHands(LLVRInput& in)
    {
        std::swap(in.move, in.turn);
        std::swap(in.trigger, in.zoom);
        std::swap(in.grip, in.grab);
        std::swap(in.teleport, in.recenter);
        std::swap(in.talk, in.shot);
        std::swap(in.aim_valid, in.left_aim_valid);
        std::swap(in.aim_pos, in.left_aim_pos);
        std::swap(in.aim_rot, in.left_aim_rot);
    }

    // The button or menu item of the UI under a point (window pixels), for the hover tick.
    const LLView* controlAt(S32 x, S32 y)
    {
        const LLVector2 scale = gViewerWindow->getDisplayScale();
        LLView* root = gViewerWindow->getRootView();
        for (LLView* view = root->childFromPoint(ll_round(x / scale.mV[VX]), ll_round(y / scale.mV[VY]), true);
             view && view != root; view = view->getParent())
        {
            if (dynamic_cast<LLButton*>(view) || dynamic_cast<LLMenuItemGL*>(view))
            {
                return view->getEnabled() ? view : nullptr;
            }
        }
        return nullptr;
    }
    const F32 STICK_OFF = 0.3f;      // and as let go below this
    const F32 LASER_LENGTH = 20.f;   // drawn length when it hits nothing
    const F32 LASER_MIN_OPACITY = 0.1f; // CosyVRLaserOpacity never hides the laser altogether
    const F32 PICK_DISTANCE = 512.f; // as far as the mouse picks
    const F32 FLY_HOLD = 0.5f;       // seconds the right stick is held up before flying starts
    const F32 ZOOM_RATE = 1.5f;      // zoom e-foldings, and orbit radians, per second at full stick
    const F32 DOUBLE_CLICK_TIME = 0.5f; // seconds
    const S32 DOUBLE_CLICK_SLOP = 40;   // pixels the laser may wander between the two clicks
    const F32 ZOOM_RETARGET = 0.1f;     // metres the laser's hit moves before the zoom focus follows it
    const F32 ZOOM_HOLD = 0.35f;        // seconds the left trigger is held before the zoom starts; a press alone does nothing
    const F32 ZOOM_BACK = 2.2f, ZOOM_UP = 0.6f; // metres the camera steps back and up from the eyes as the zoom starts
    const F32 ZOOM_FREE_DISTANCE = 10.f; // metres along the laser for the focus when it hits no object
    const F32 GRAB_HOLD = 0.4f;         // seconds the left grip is held before it takes the panel: a brush must not move it
    const S32 PIE_POPPED_RADIUS = 178;  // UI units: piemenu.cpp's radius 96, popped up 1.7 times, its shading ring 1.09 times that

    // Laser steadying, see LLViewerVR::steady(): cutoff frequencies in Hz, and how much a
    // swing of one radian per second raises the cutoff.
    const F32 STEADY_MIN_CUTOFF = 1.f;
    const F32 STEADY_BETA = 2.f; // 0.5 degree tremor at 30 fps comes out 0.08; a 30 degree swing settles in 4 frames
    const F32 STEADY_SPEED_CUTOFF = 1.f;

    // Share of the way a first-order low-pass filter moves towards its input in dt seconds.
    F32 lowPass(F32 cutoff, F32 dt)
    {
        return 1.f - expf(-dt * F_TWO_PI * cutoff);
    }

    // Comfort vignette, CosyVRVignette 1 to 3 (low to high): the angle off the line of sight
    // where it starts to darken, and where it is black. As in Meta's comfort vignette, moving
    // and turning both close it in (but not a snap turn, which has no motion to feel), within
    // VIGNETTE_IN seconds. It stays closed while the motion goes on, through the pauses
    // between stick pushes and the frames in which the avatar's position does not move (it
    // opened a little in each and read as blinking), and opens again within VIGNETTE_OUT
    // once the view has been still for VIGNETTE_HOLD.
    const F32 VIGNETTE_CLEAR[3] = { 50.f, 38.f, 26.f }, VIGNETTE_BLACK[3] = { 70.f, 58.f, 45.f }; // degrees
    const F32 VIGNETTE_IN = 0.25f, VIGNETTE_OUT = 0.5f, VIGNETTE_HOLD = 0.4f;
    // Rising and sinking count for this much of their speed: flying up or down closed the
    // vignette almost over the whole view.
    const F32 VIGNETTE_VERTICAL = 0.35f;
    // In one frame: the avatar was sent somewhere (a teleport, a region crossing), not moved.
    const F32 VIGNETTE_JUMP = 1.5f;      // metres
    const F32 VIGNETTE_TURN_JUMP = 1.f;  // radians; snap turns are told apart by mSnapped

    // Whether the avatar's step of `step` metres in `dt` seconds was a jump rather than
    // motion going on at last frame's `speed` (m/s). A fixed distance alone took fast flying
    // at a low frame rate for a jump in every frame, and the blinks kept the view black.
    bool isJump(F32 step, F32 speed, F32 dt)
    {
        return step > VIGNETTE_JUMP + 2.f * speed * dt;
    }

    // How far the vignette closes in while the view moves at `level_speed` and
    // `vertical_speed` (m/s) and turns at `turn_rate` (rad/s): fully from walking pace, or
    // from 60 degrees a second.
    F32 vignetteTarget(F32 level_speed, F32 vertical_speed, F32 turn_rate)
    {
        const F32 speed = sqrtf(level_speed * level_speed + powf(vertical_speed * VIGNETTE_VERTICAL, 2.f));
        const F32 moving = (speed - 0.5f) / 2.5f;
        const F32 turning = (fabsf(turn_rate) - 10.f * DEG_TO_RAD) / (50.f * DEG_TO_RAD);
        return llclamp(llmax(moving, turning), 0.f, 1.f);
    }

    // The strongest of `target` over the motion going on: it comes down only once it has been
    // below it for VIGNETTE_HOLD seconds. `held` and `since` are kept between frames.
    F32 holdPeak(F32 target, F32& held, F32& since, F32 dt)
    {
        since += dt;
        if (target >= held || since > VIGNETTE_HOLD)
        {
            held = target;
            since = 0.f;
        }
        return held;
    }

    // Change of heading from `from` to `to`, the short way round.
    F32 headingChange(F32 from, F32 to)
    {
        F32 change = fmodf(to - from, F_TWO_PI);
        if (change > F_PI)
        {
            change -= F_TWO_PI;
        }
        else if (change < -F_PI)
        {
            change += F_TWO_PI;
        }
        return change;
    }

    // Come up too high, the keyboard hid the bottom of a window that stands low: the last
    // messages and the line typed in (Sinan). It comes up as much lower as that takes, but no
    // more than KEYBOARD_DROP (about what Sinan pulled it down by; any lower and typing gets
    // hard). For the rest the panel turns up round the eyes while the keyboard is up, as a
    // phone moves the page up. With the window's middle at the eyes' level and its bottom still
    // hidden (a large keyboard drawn near, a tall window), the keyboard goes down after all,
    // to KEYBOARD_LOWEST below them. See clearKeyboard() and liftPanel().
    const F32 KEYBOARD_DROP = 8.f * DEG_TO_RAD;
    const F32 KEYBOARD_LOWEST = 30.f * DEG_TO_RAD;
    const F32 KEYBOARD_GAP = 1.5f * DEG_TO_RAD; // between the window's bottom and the keyboard's top
    const F32 LIFT_LEAST = 1.f * DEG_TO_RAD;    // less than this is not worth moving the panel for
    const F32 LIFT_RATE = 1.f; // Hz

    // A keyboard's place as seen from the eyes: the heading, pitch and distance of its middle,
    // then the heading and pitch it faces, and how far it is turned about that from level
    // (facing()): it leans as the window it is under does, see rollKeyboard().
    void poseOf(const float eyes[3], const float centre[3], const float rot[4], F32 pose[6])
    {
        const float AWAY[3] = { 0.f, 0.f, -1.f }, ACROSS[3] = { 1.f, 0.f, 0.f };
        const float from[3] = { centre[0] - eyes[0], centre[1] - eyes[1], centre[2] - eyes[2] };
        float face[3], level[4], level_across[3], across[3];
        rotate(rot, AWAY, face);
        pose[0] = headingOf(from);
        pose[1] = pitchOf(from);
        pose[2] = sqrtf(from[0] * from[0] + from[1] * from[1] + from[2] * from[2]);
        pose[3] = headingOf(face);
        pose[4] = pitchOf(face);
        facing(face, level);
        rotate(level, ACROSS, level_across);
        rotate(rot, ACROSS, across);
        const LLVector3 a(level_across[0], level_across[1], level_across[2]), b(across[0], across[1], across[2]);
        pose[5] = atan2f((a % b) * LLVector3(-face[0], -face[1], -face[2]), a * b); // about its own +Z
    }

    void placePose(const float eyes[3], const F32 pose[6], float centre[3], float rot[4])
    {
        float dir[3];
        direction(pose[0], pose[1], dir);
        for (S32 i = 0; i < 3; ++i)
        {
            centre[i] = eyes[i] + dir[i] * pose[2];
        }
        direction(pose[3], pose[4], dir);
        facing(dir, rot);
        const F32 s = sinf(pose[5] / 2.f), c = cosf(pose[5] / 2.f); // rot = rot * (turn about +Z)
        const float a[4] = { rot[0], rot[1], rot[2], rot[3] };
        rot[0] = a[0] * c + a[1] * s;
        rot[1] = a[1] * c - a[0] * s;
        rot[2] = a[2] * c + a[3] * s;
        rot[3] = a[3] * c - a[2] * s;
    }

    // A rectangle as the eyes see it: the heading of its middle, the pitches of its top,
    // middle and bottom, radians.
    struct Seen
    {
        F32 heading, top, middle, bottom;
    };

    // `dx`, `dy`: its middle on the panel, see panelPoint().
    Seen seenFrom(const float eyes[3], const float centre[3], const float rot[4], F32 radius, F32 dx, F32 dy, F32 height)
    {
        float middle[3], top[3], bottom[3];
        panelPoint(centre, rot, radius, dx, dy, middle);
        panelPoint(centre, rot, radius, dx, dy + height / 2.f, top);
        panelPoint(centre, rot, radius, dx, dy - height / 2.f, bottom);
        for (float* point : { middle, top, bottom })
        {
            for (S32 i = 0; i < 3; ++i)
            {
                point[i] -= eyes[i];
            }
        }
        // As far above and below the middle as they are seen, along the rectangle's own up: on a
        // panel tilted up or down a window off its middle leans, and its bottom edge's middle
        // stood less far below the middle's pitch than the window reaches down.
        const LLVector3 m(middle[0], middle[1], middle[2]), t(top[0], top[1], top[2]), b(bottom[0], bottom[1], bottom[2]);
        auto apart = [](const LLVector3& u, const LLVector3& v) { return atan2f((u % v).length(), u * v); };
        const F32 pitch = pitchOf(middle);
        return { headingOf(middle), pitch + apart(m, t), pitch, pitch - apart(m, b) };
    }

    // Turns a quad by `angle` round the eyes, about `axis` (a unit vector) through them.
    void turnAbout(const float eyes[3], const float axis[3], F32 angle, float centre[3], float rot[4])
    {
        const F32 s = sinf(angle / 2.f);
        const float turn[4] = { axis[0] * s, axis[1] * s, axis[2] * s, cosf(angle / 2.f) };
        const float from[3] = { centre[0] - eyes[0], centre[1] - eyes[1], centre[2] - eyes[2] };
        const float r[4] = { rot[0], rot[1], rot[2], rot[3] };
        rotate(turn, from, centre);
        for (S32 i = 0; i < 3; ++i)
        {
            centre[i] += eyes[i];
        }
        rot[0] = turn[3] * r[0] + turn[0] * r[3] + turn[1] * r[2] - turn[2] * r[1]; // rot = turn * rot
        rot[1] = turn[3] * r[1] - turn[0] * r[2] + turn[1] * r[3] + turn[2] * r[0];
        rot[2] = turn[3] * r[2] + turn[0] * r[1] - turn[1] * r[0] + turn[2] * r[3];
        rot[3] = turn[3] * r[3] - turn[0] * r[0] - turn[1] * r[1] - turn[2] * r[2];
    }

    // Up round the eyes, about the level axis across `heading`: what is seen that way goes
    // straight up, as far from the eyes and as square on to them as before.
    void turnUp(const float eyes[3], F32 heading, F32 angle, float centre[3], float rot[4])
    {
        const float axis[3] = { cosf(heading), 0.f, -sinf(heading) };
        turnAbout(eyes, axis, angle, centre, rot);
    }

    // The line of sight from the eyes to `point`, a unit vector.
    LLVector3 sightOf(const float eyes[3], const float point[3])
    {
        LLVector3 sight(point[0] - eyes[0], point[1] - eyes[1], point[2] - eyes[2]);
        sight.normalize();
        return sight;
    }

    // How far the direction `across` a quad at `point` (its +X) leans from level as the eyes
    // see it: turned about the line of sight to it, radians, as turnAbout() turns. Straight
    // above or below the eyes nothing is level: 0.
    F32 leanOf(const float eyes[3], const float point[3], const float across[3])
    {
        const LLVector3 sight = sightOf(eyes, point), a(across[0], across[1], across[2]);
        LLVector3 level = sight % LLVector3(0.f, 1.f, 0.f), seen = a - sight * (a * sight);
        if (level.length() < 1e-4f || seen.length() < 1e-4f)
        {
            return 0.f;
        }
        level.normalize();
        seen.normalize();
        return atan2f((level % seen) * sight, level * seen);
    }

    void checkVignette()
    {
        llassert_always(vignetteTarget(0.f, 0.f, 0.f) == 0.f);
        llassert_always(vignetteTarget(0.3f, 0.f, 5.f * DEG_TO_RAD) == 0.f); // standing: an avatar's sway is no motion
        llassert_always(vignetteTarget(3.2f, 0.f, 0.f) == 1.f);              // walking
        llassert_always(vignetteTarget(0.f, 0.f, -120.f * DEG_TO_RAD) == 1.f); // smooth turning at full stick
        llassert_always(vignetteTarget(0.f, 4.f, 0.f) < 0.4f);               // rising, as flying up does
        F32 held = 0.f, since = 0.f;
        llassert_always(holdPeak(1.f, held, since, 0.03f) == 1.f);
        llassert_always(holdPeak(0.f, held, since, 0.2f) == 1.f);  // a pause between pushes
        llassert_always(holdPeak(0.f, held, since, 0.15f) == 1.f);
        llassert_always(holdPeak(0.f, held, since, 0.1f) == 0.f);  // still for longer than VIGNETTE_HOLD
        llassert_always(holdPeak(0.6f, held, since, 0.03f) == 0.6f);
        llassert_always(fabsf(headingChange(179.f * DEG_TO_RAD, -179.f * DEG_TO_RAD) - 2.f * DEG_TO_RAD) < 1e-4f);
        llassert_always(fabsf(headingChange(-179.f * DEG_TO_RAD, 179.f * DEG_TO_RAD) + 2.f * DEG_TO_RAD) < 1e-4f);
        llassert_always(SMOOTH_TURN_FASTEST * 0.1f < VIGNETTE_TURN_JUMP); // the fastest smooth turn at 10 fps is no jump
        llassert_always(20.f / 15.f < VIGNETTE_JUMP);                     // nor is flying at 20 m/s at 15 fps
        llassert_always(isJump(150.f, 0.f, 0.03f));                       // a teleport
        llassert_always(!isJump(2.5f, 2.2f / 0.03f, 0.03f));              // flying fast at 30 fps
        llassert_always(!isJump(4.f, 2.f / 0.03f, 0.06f));                // the same through a slow frame
        llassert_always(isJump(150.f, 2.2f / 0.03f, 0.03f));              // a teleport while flying fast
    }

    // CosyVRLaserColor: the laser's colour by the name the settings window stores; red otherwise.
    LLColor4 laserColour(const std::string& name)
    {
        static const std::pair<const char*, LLColor4> COLOURS[] = {
            { "orange", LLColor4(1.f, 0.55f, 0.1f) }, { "yellow", LLColor4(1.f, 0.9f, 0.2f) },
            { "green", LLColor4(0.3f, 1.f, 0.35f) },  { "blue", LLColor4(0.25f, 0.55f, 1.f) },
            { "purple", LLColor4(0.7f, 0.35f, 1.f) }, { "white", LLColor4(1.f, 1.f, 1.f) } };
        for (const auto& colour : COLOURS)
        {
            if (name == colour.first)
            {
                return colour.second;
            }
        }
        return LLColor4(1.f, 0.25f, 0.2f);
    }

    LLColor4 laserColour() // as set, with its opacity
    {
        static LLCachedControl<std::string> colour_name(gSavedSettings, "CosyVRLaserColor", "red");
        static LLCachedControl<F32> opacity(gSavedSettings, "CosyVRLaserOpacity", 1.f);
        LLColor4 colour = laserColour(colour_name);
        colour.mV[VALPHA] = llclamp((F32)opacity, LASER_MIN_OPACITY, 1.f);
        return colour;
    }

    // The conversation window that "chat only" centres on the line of sight: the first one shown on its own.
    LLFloater* chatFloater()
    {
        for (const char* name : CHAT_FLOATERS)
        {
            for (LLFloater* floater : LLFloaterReg::getFloaterList(name))
            {
                if (floater->isShown() && !floater->getHost())
                {
                    return floater;
                }
            }
        }
        return nullptr;
    }

    // Self-check of the two conversions above; cheap, runs once when VR is switched on.
    void checkConventions()
    {
        const float identity[4] = { 0.f, 0.f, 0.f, 1.f };
        const float quarter_turn_left[4] = { 0.f, sinf(F_PI_BY_TWO / 2.f), 0.f, cosf(F_PI_BY_TWO / 2.f) }; // +90 deg about +Y
        const float forward[3] = { 0.f, 0.f, -1.f };
        float out[3];
        rotate(identity, forward, out);
        llassert_always(trackingToLocal(out) == LLVector3(1.f, 0.f, 0.f));              // looking ahead = +X
        rotate(quarter_turn_left, forward, out);
        llassert_always((trackingToLocal(out) - LLVector3(0.f, 1.f, 0.f)).length() < 1e-4f); // head turned left = +Y

        // A panel held along a laser pointing up and to the right faces back down it.
        const float dir[3] = { 0.48f, 0.6f, -0.64f };
        const float face[3] = { 0.f, 0.f, 1.f };
        float q[4];
        facing(dir, q);
        rotate(q, face, out);
        llassert_always(fabsf(out[0] + dir[0]) + fabsf(out[1] + dir[1]) + fabsf(out[2] + dir[2]) < 1e-4f);

        // Heading and pitch go there and back; none of either is straight ahead.
        direction(0.7f, -0.4f, out);
        llassert_always(fabsf(headingOf(out) - 0.7f) < 1e-4f && fabsf(pitchOf(out) + 0.4f) < 1e-4f);
        direction(0.f, 0.f, out);
        llassert_always(fabsf(out[0]) + fabsf(out[1]) + fabsf(out[2] + 1.f) < 1e-4f);

        // The keyboard comes up ahead and below the eyes, its face turned up towards them.
        const float eyes[3] = { 0.f, 0.f, 0.f };
        float ahead[3], centre[3], keyboard[4];
        direction(0.f, -KEYBOARD_BELOW, ahead);
        placeAlong(eyes, ahead, 0.8f, 0.f, 0.f, centre, keyboard);
        rotate(keyboard, face, out);
        llassert_always(centre[1] < -0.4f && centre[2] < -0.5f && out[1] > 0.5f && out[2] > 0.5f);
    }
}

void LLViewerVR::updateEnabled()
{
    // Toggled with Ctrl+Alt+F7, see LLViewerWindow::handleTranslatedKeyDown().
    static LLCachedControl<bool> enabled(gSavedSettings, "VREnabled", false);

    if (enabled && !mBackend.isInitialized())
    {
        LL_INFOS("VR") << "VR enabled, starting OpenXR" << LL_ENDL;
        checkConventions();
        checkSteady();
        checkPlacement();
        checkVignette();
        checkCurve();
        LLVRKeyboard::selfCheck();
        std::string error;
        if (!mBackend.init(error))
        {
            gSavedSettings.setBOOL("VREnabled", false);
            LLNotificationsUtil::add("GenericAlert", LLSD().with("MESSAGE", "VR could not be started: " + error));
            return;
        }
        mPanelVisible = mChatOnly = mUnread = mChatCentred = false; // VR starts with the panel hidden; the menu button shows it
        // The sizes and distances the panel and keyboard were last given.
        mPanelWidth = llclamp(gSavedSettings.getF32("CosyVRPanelWidth"), PANEL_NARROW, PANEL_WIDE);
        mPanelDistance = llclamp(gSavedSettings.getF32("CosyVRPanelDistance"), PANEL_NEAR, PANEL_FAR);
        mKeyboardWidth = llclamp(gSavedSettings.getF32("CosyVRKeyboardWidth"), KEYBOARD_NARROW, KEYBOARD_WIDE);
        mKeyboardAhead = llclamp(gSavedSettings.getF32("CosyVRKeyboardReach"), PANEL_NEAR, PANEL_FAR);
        mKeyboardBelow = llclamp(gSavedSettings.getF32("CosyVRKeyboardBelow"), 0.f, 80.f) * DEG_TO_RAD;
        applyGraphics(true);
        gIdleCallbacks.addFunction(onIdle, this);
        // Instant messages; nearby chat comes through noteChat().
        mIMConnection = LLIMModel::instance().addNewMsgCallback([this](const LLSD& msg)
        {
            static LLCachedControl<bool> private_only(gSavedSettings, "CosyVRMessageDotPrivateOnly", true);
            const LLIMModel::LLIMSession* session = LLIMModel::instance().findIMSession(msg["session_id"].asUUID());
            if (!msg["is_region_msg"].asBoolean() && (!private_only || (session && session->isP2PSessionType())))
            {
                noteMessage(msg["from_id"].asUUID());
            }
        });
        // An offer from someone (a teleport, a friendship, an item) goes into the conversation
        // with them as a panel, which LLIMModel adds silently: no dot for it before v0.6.21.
        if (LLNotificationChannelPtr offers = LLNotifications::instance().getChannel("Offer"))
        {
            mOfferConnection = offers->connectChanged([this](const LLSD& change)
            {
                LLNotificationPtr offer = change["sigtype"].asString() == "add" ? LLNotifications::instance().find(change["id"].asUUID())
                                                                                : LLNotificationPtr();
                if (offer && offer->canLogToIM() && offer->hasFormElements()) // as LLOfferHandler puts it into the conversation
                {
                    noteMessage(offer->getPayload()["from_id"].asUUID());
                }
                return false;
            });
        }
        // The headset paces the frames; waiting for the monitor's vsync as well would cap and
        // judder VR at the monitor's refresh rate.
        gViewerWindow->getWindow()->toggleVSync(false);
    }
    else if (mBackend.isInitialized() && (!enabled || !mBackend.isAlive()))
    {
        LL_INFOS("VR") << (enabled ? "VR session ended by the runtime" : "VR disabled") << LL_ENDL;
        gSavedSettings.setBOOL("VREnabled", false);
        shutdown();
    }
}

void LLViewerVR::shutdown()
{
    mEye = -1;
    mSecondPass = false;
    const bool was_running = mBackend.isInitialized();
    mBackend.shutdown();
    mLaserValid = mPanelHit = mWorldHit = mFirstPerson = mLeftLaserValid = mLeftPanelHit = false;
    mSteady.valid = mLeftSteady.valid = mMotionValid = false;
    mVignette = mBlink = mVignetteHeld = 0.f;
    for (ControllerModel*& model : sControllerModels)
    {
        delete model; // its texture with it, while GL is still there
        model = nullptr;
    }
    mKeyboardShown = mKeyboardWanted = mWristShown = mArcAiming = mArcValid = mOwnZoom = mPanelFollowing = mTitleDrag = false;
    mLift = mLiftTo = 0.f;
    mArc.clear();
    applyGraphics(false);
    mKeyboardHit[0] = mKeyboardHit[1] = LLVRKeyboard::Hit();
    mDragHand = mRepeatHand = -1;
    mIMConnection.disconnect();
    mOfferConnection.disconnect();
    if (was_running && gViewerWindow)
    {
        gViewerWindow->getWindow()->toggleVSync(gSavedSettings.getBOOL("RenderVSyncEnable"));
        mInputFresh = false;
        applyInput(); // lets go of any button or stick still held, shows the own avatar again
    }
    gIdleCallbacks.deleteFunction(onIdle, this);
    mShotWanted = false; // its eye and layers belong to this session
    mPanelVisible = mChatOnly = false;
    mPopped.clear();
    giveRoomBack(nullptr); // the windows are on the desktop again
    LLFloater* centred = mChatCentredWindow.get();
    if (centred && LLCoordGL(centred->getRect().mLeft, centred->getRect().mBottom) == mChatMiddle)
    {
        centred->setOrigin(mChatDesktop.mX, mChatDesktop.mY); // see centreChat()
    }
    mChatCentredWindow = LLHandle<LLFloater>();
}

void LLViewerVR::beginEye()
{
    if (mShotRendering)
    {
        mEye = 1; // the right eye as the last frame placed it, nothing begun at the runtime
        setEyeCamera();
        return;
    }
    if (!mSecondPass)
    {
        mEye = -1;
        mLaserValid = mPanelHit = mWorldHit = mFirstPerson = mLeftLaserValid = mLeftPanelHit = false;
        updateEnabled();
        if (!mBackend.isInitialized() || !mBackend.beginFrame(mEyes))
        {
            return; // not in VR, or the runtime does not want this frame: render normally
        }

        if (mBackend.takeRecentered())
        {
            // The poses jumped: the steadied lasers start over, the panel and keyboard come
            // back in front of the eyes (the keyboard as it is shown again, see updateKeyboard()).
            mSteady.valid = mLeftSteady.valid = false;
            if (mPanelVisible)
            {
                placePanel(chatFloater()); // as bringUpPanel() does
            }
            mKeyboardShown = false;
        }

        // The agent camera has just positioned the viewer camera. Use it as the origin of the
        // tracking space, keeping only its heading so that the horizon always stays level.
        LLViewerCamera& camera = LLViewerCamera::instance();
        mBaseOrigin = camera.getOrigin();
        mBaseAt = camera.getAtAxis();
        mBaseLeft = camera.getLeftAxis();
        mBaseUp = camera.getUpAxis();
        // Heading from the left axis: it stays horizontal (the camera never rolls), while the
        // at axis loses its horizontal part when looking straight up or down.
        F32 yaw = atan2f(-mBaseLeft.mV[VX], mBaseLeft.mV[VY]);

        // Unless the camera was sent somewhere (zoom, see applyInput()), look from the
        // avatar's own eyes instead: where mouselook puts the camera (see
        // LLAgentCamera::calcCameraPositionTargetGlobal()), heading where the avatar faces.
        // A script or a seat taking the camera (a follow camera, a fixed view) would move and
        // turn the view without the user, what sickens most in VR: with CosyVRIgnoreScriptCamera
        // the view stays at the eyes then too. Only CosyVR's own zoom moves it.
        static LLCachedControl<bool> keep_eyes(gSavedSettings, "CosyVRIgnoreScriptCamera", true);
        const ECameraMode mode = gAgentCamera.getCameraMode();
        if (gAgentCamera.getFocusOnAvatar())
        {
            mOwnZoom = false;
        }
        const bool own_view = mode == CAMERA_MODE_THIRD_PERSON && gAgentCamera.getFocusOnAvatar();
        const bool taken = keep_eyes && !mOwnZoom
            && (mode == CAMERA_MODE_FOLLOW || (mode == CAMERA_MODE_THIRD_PERSON && !gAgentCamera.getFocusOnAvatar()));
        if ((own_view || taken) && isAgentAvatarValid() && gAgentAvatarp->mDrawable.notNull())
        {
            mFirstPerson = true;
            mZoomYawOffset = 0.f;
            LLQuaternion heading = gAgent.getFrameAgent().getQuaternion();
            LLVector3 head(0.f, 0.f, gAgentAvatarp->mHeadOffset.mV[VZ]);
            if (gAgentAvatarp->isSitting())
            {
                head.mV[VZ] += 0.1f;
            }
            // CosyVREyeHeightMode 1: the eyes at the user's own height above the avatar's feet,
            // so the world has the size the body knows, however tall the avatar is.
            static LLCachedControl<S32> eye_mode(gSavedSettings, "CosyVREyeHeightMode", 0);
            static LLCachedControl<F32> body_height(gSavedSettings, "CosyVRBodyHeight", 1.7f);
            const F32 own_height = llclamp((F32)body_height, 1.f, 2.3f);
            LLViewerObject* seat = (LLViewerObject*)gAgentAvatarp->getParent();
            if (gAgentAvatarp->isSitting() && seat)
            {
                gAgentAvatarp->updateHeadOffset();
                head.mV[VX] = gAgentAvatarp->mHeadOffset.mV[VX];
                head.mV[VY] = gAgentAvatarp->mHeadOffset.mV[VY];
                head.mV[VZ] = gAgentAvatarp->mHeadOffset.mV[VZ] + 0.1f;
                mBaseOrigin = (gAgentAvatarp->getPosition() + head * gAgentAvatarp->getRotation()) * seat->getRenderMatrix();
                // Mode 1 on a seat (left out until v0.6.21: the height slider did nothing there).
                // The seat holds the pelvis up, not the legs, so the eyes move by a share of the
                // height difference, straight up or down. Not by scaling mHeadOffset: that is the
                // eyes' height above the avatar's root, which a seat's pose can put below the
                // eyes; on such a seat the slider worked backwards and barely (Sinan, 10.12).
                const F32 avatar_height = gAgentAvatarp->mBodySize.mV[VZ]; // feet to the top of the head
                if (eye_mode == 1 && avatar_height > 0.5f)
                {
                    mBaseOrigin.mV[VZ] += SEATED_HEIGHT_SHARE * (own_height - avatar_height);
                }
                if (!((LLViewerObject*)gAgentAvatarp->getRoot())->flagCameraDecoupled())
                {
                    heading *= seat->getRenderRotation();
                }
            }
            else
            {
                F32 fixup = 0.f;
                if (!gAgentAvatarp->isSitting() && gAgentAvatarp->hasPelvisFixup(fixup))
                {
                    head.mV[VZ] -= fixup;
                }
                mBaseOrigin = gAgentAvatarp->getRenderPosition() + head * gAgentAvatarp->getRenderRotation();
                if (eye_mode == 1)
                {
                    const F32 feet = gAgentAvatarp->getRenderPosition().mV[VZ] - gAgentAvatarp->getPelvisToFoot();
                    mBaseOrigin.mV[VZ] = feet + own_height - EYES_BELOW_TOP;
                }
            }
            const LLVector3 at = LLVector3::x_axis * heading;
            if (gAgentAvatarp->isSitting())
            {
                mYawOffset = 0.f;
            }
            yaw = atan2f(at.mV[VY], at.mV[VX]) + mYawOffset;
            mBaseAt.set(cosf(yaw), sinf(yaw), 0.f);
            mBaseLeft.set(-sinf(yaw), cosf(yaw), 0.f);
            mBaseUp = LLVector3::z_axis;
        }
        else
        {
            yaw += mZoomYawOffset;
        }
        updateVignette(yaw);
        mBaseYawCos = cosf(yaw);
        mBaseYawSin = sinf(yaw);
        mEye = 0;

        mInputFresh = mBackend.getInput(mInput);
        static LLCachedControl<bool> left_handed(gSavedSettings, "CosyVRLeftHanded", false);
        if (mInputFresh && left_handed)
        {
            swapHands(mInput);
        }
        if (mInputFresh)
        {
            updatePointer();
        }
        followPanel();
    }
    mSecondPass = false;

    if (mEye >= 0)
    {
        setEyeCamera();
    }
}

// Camera-local vector to agent (region) coordinates: turn by the base heading about +Z.
LLVector3 LLViewerVR::toAgent(const LLVector3& v) const
{
    return LLVector3(v.mV[VX] * mBaseYawCos - v.mV[VY] * mBaseYawSin,
                     v.mV[VX] * mBaseYawSin + v.mV[VY] * mBaseYawCos,
                     v.mV[VZ]);
}

void LLViewerVR::setEyeCamera()
{
    const LLVREye& eye = mEyes[mEye];

    const float forward[3] = { 0.f, 0.f, -1.f };
    const float upward[3] = { 0.f, 1.f, 0.f };
    float rotated[3];
    rotate(eye.rot, forward, rotated);
    const LLVector3 at = toAgent(trackingToLocal(rotated));
    rotate(eye.rot, upward, rotated);
    const LLVector3 up = toAgent(trackingToLocal(rotated));

    LLViewerCamera& camera = LLViewerCamera::instance();
    camera.setOrigin(mBaseOrigin + toAgent(trackingToLocal(eye.pos)));
    camera.setAxes(at, up % at, up);
}

bool LLViewerVR::endEye()
{
    if (mEye < 0)
    {
        mBackend.endFrame(); // no-op unless a frame was begun that the runtime did not want rendered
        return false;
    }

    if (!mShotRendering) // comfort effects, drawn in window pixels: a screenshot gets neither
    {
        drawVignette(); // under the lasers: what is pointed at stays seen
    }
    drawControllers();
    if (mLaserValid)
    {
        drawLaser(mLaserStart, mLaserDir, mLaserLength);
    }
    if (mLeftLaserValid)
    {
        drawLaser(mLeftLaserStart, mLeftLaserDir, mLeftLaserLength);
    }
    drawArc();
    if (mUnread && !mPanelVisible)
    {
        drawMessageDot(0.f, LLColor4(1.f, 0.55f, 0.1f));
    }
    if (mTalkDown || (LLVoiceClient::instanceExists() && LLVoiceClient::getInstance()->getPTTIsToggle()
                      && LLVoiceClient::getInstance()->getUserPTTState()))
    {
        drawMessageDot(0.04f, LLColor4(0.3f, 1.f, 0.4f)); // the microphone is on
    }
    if (mShotRendering)
    {
        mEye = -1; // the screenshot's eye stays in its own image, see takeScreenshot()
        return false;
    }
    drawBlink();
    const LLRect view = gViewerWindow->getWorldViewRectRaw();
    mBackend.submitEye(mEye, view.mLeft, view.mBottom, view.getWidth(), view.getHeight());

    if (mEye == 0)
    {
        mEye = 1;
        mSecondPass = true;
        return true;
    }

    mEye = -1;
    // A screenshot is what the right eye sees, with the panel, keyboard and wrist menu as they
    // are drawn now laid over it. The eye is rendered again for it at the next idle (takeScreenshot()):
    // this frame's image has the window's size, squeezed into the eye's shape.
    ShotLayer* shot_panel = nullptr;
    ShotLayer* shot_keyboard = nullptr;
    ShotLayer* shot_wrist = nullptr;
    if (mShotPending)
    {
        mShotPending = false;
        mShotWanted = true;
        mShotPanel = mShotKeyboard = mShotWrist = ShotLayer();
        shot_panel = &mShotPanel;
        shot_keyboard = &mShotKeyboard;
        shot_wrist = mShotByWrist ? nullptr : &mShotWrist;
    }
    if (panelShown())
    {
        drawPanel(shot_panel);
    }
    if (mKeyboardShown)
    {
        drawKeyboard(shot_keyboard);
    }
    if (mWristShown)
    {
        drawWrist(shot_wrist);
    }
    mBackend.endFrame();

    // Put the camera back so the rest of the frame sees what the agent camera intended.
    LLViewerCamera& camera = LLViewerCamera::instance();
    camera.setOrigin(mBaseOrigin);
    camera.setAxes(mBaseAt, mBaseLeft, mBaseUp);
    gViewerWindow->setup3DRender(); // re-cache matrices and frustum planes for that camera (picking, name tags)
    return false;
}

const F32* LLViewerVR::eyeTanFov() const
{
    // Reflection probes render through the same camera while an eye is in progress and must
    // keep their own 90 degree projection.
    return (mEye >= 0 && !gCubeSnapshot) ? mEyes[mEye].tan_fov : nullptr;
}

// Works out where the right controller points: at the keyboard, the UI panel, or else into
// the world. While the left grip is held the panel is carried along on the laser instead.
void LLViewerVR::updatePointer()
{
    updateLeftPointer();
    updateWrist();
    if (!mInput.aim_valid)
    {
        mGrabbing = false;
        mSteady.valid = false;
        mKeyboardHit[0] = LLVRKeyboard::Hit();
        return;
    }
    steady(mSteady, mInput.aim_pos, mInput.aim_rot, (F32)gFrameIntervalSeconds);
    const float* dir = mSteady.dir;
    const float* pos = mSteady.pos;

    mLaserValid = true;
    mLaserStart = mBaseOrigin + toAgent(trackingToLocal(pos));
    mLaserDir = toAgent(trackingToLocal(dir));
    mLaserLength = LASER_LENGTH;

    // While A is held the arc takes the place of the laser; letting go teleports, see applyInput().
    mArcAiming = false;
    if (mInput.teleport && !mGrabbing)
    {
        updateArc(pos, dir);
        mLaserValid = false;
        mKeyboardHit[0] = LLVRKeyboard::Hit();
        return;
    }

    if (mTitleDrag) // see startTitleDrag()
    {
        float eyes[3], point[3], look[3];
        for (S32 i = 0; i < 3; ++i)
        {
            eyes[i] = (mEyes[0].pos[i] + mEyes[1].pos[i]) / 2.f;
            point[i] = pos[i] + dir[i] * mTitleDragAlong - eyes[i];
        }
        const F32 pitch = llclamp(pitchOf(point) + mTitleDragPitch, -80.f * DEG_TO_RAD, 80.f * DEG_TO_RAD);
        direction(headingOf(point) + mTitleDragHeading, pitch, look);
        placeAlong(eyes, look, mTitleDragDistance, mTitleDragX, mTitleDragY, mPanelCentre, mPanelRot, panelRadius());
        mLaserLength = mTitleDragAlong;
        mKeyboardHit[0] = LLVRKeyboard::Hit();
        return;
    }

    if (mGrabLong && mPanelVisible)
    {
        if (!mGrabbing)
        {
            mGrabbing = true;
            mLift = mLiftTo = 0.f; // moved by hand, it stays there: see liftPanel()
            const LLVector3 to_panel(mPanelCentre[0] - pos[0], mPanelCentre[1] - pos[1], mPanelCentre[2] - pos[2]);
            mGrabDistance = to_panel.length();
        }
        // Right stick: forward and back moves the panel along the laser, sideways resizes it.
        const F32 step = PANEL_RATE * llmin((F32)gFrameIntervalSeconds, 0.1f);
        mGrabDistance = llclamp(mGrabDistance * expf(mInput.turn[1] * step), PANEL_NEAR, PANEL_FAR);
        mPanelWidth = llclamp(mPanelWidth * expf(mInput.turn[0] * step), PANEL_NARROW, PANEL_WIDE);
        for (S32 i = 0; i < 3; ++i)
        {
            mPanelCentre[i] = pos[i] + dir[i] * mGrabDistance;
        }
        facing(dir, mPanelRot);
        const LLVector3 from_eyes(mPanelCentre[0] - (mEyes[0].pos[0] + mEyes[1].pos[0]) / 2.f,
                                  mPanelCentre[1] - (mEyes[0].pos[1] + mEyes[1].pos[1]) / 2.f,
                                  mPanelCentre[2] - (mEyes[0].pos[2] + mEyes[1].pos[2]) / 2.f);
        mPanelDistance = llclamp(from_eyes.length(), PANEL_NEAR, PANEL_FAR); // placePanel() keeps it
        mLaserLength = mGrabDistance;
        mKeyboardHit[0] = LLVRKeyboard::Hit();
        return;
    }
    if (mGrabbing) // let go: the next session starts with this size and distance
    {
        gSavedSettings.setF32("CosyVRPanelWidth", mPanelWidth);
        gSavedSettings.setF32("CosyVRPanelDistance", mPanelDistance);
    }
    mGrabbing = false;

    if (pointAtWrist(pos, dir, mLaserLength))
    {
        mKeyboardHit[0] = LLVRKeyboard::Hit();
        return;
    }
    if (pointAtKeyboard(0, pos, dir, mLaserLength))
    {
        mKeyboard.swipeMove(mKeyboardX[0], mKeyboardY[0]);
        return;
    }
    if (hitPanel(pos, dir, mPointerX, mPointerY, mLaserLength))
    {
        mPanelHit = true;
        return;
    }

    LLVector4a start, end, hit;
    start.load3(mLaserStart.mV);
    end.load3((mLaserStart + mLaserDir * PICK_DISTANCE).mV);
    S32 face = -1;
    if (gPipeline.lineSegmentIntersectInWorld(start, end, false, false, true, false, &face, nullptr, nullptr, &hit))
    {
        mWorldHit = true;
        mWorldHitPos.set(hit.getF32ptr());
        mLaserLength = (mWorldHitPos - mLaserStart).length();
    }
}

// The left hand points only while the on-screen keyboard is up (shown last frame), so that
// both hands can type; the rest of the time its trigger and grip have other jobs. Not while
// the right hand swipes a word, which takes no other hand.
void LLViewerVR::updateLeftPointer()
{
    if (!mInput.left_aim_valid || !mKeyboardShown || mKeyboard.swiping())
    {
        mLeftSteady.valid = false;
        mKeyboardHit[1] = LLVRKeyboard::Hit();
        return;
    }
    steady(mLeftSteady, mInput.left_aim_pos, mInput.left_aim_rot, (F32)gFrameIntervalSeconds);
    mLeftLaserValid = true;
    mLeftLaserStart = mBaseOrigin + toAgent(trackingToLocal(mLeftSteady.pos));
    mLeftLaserDir = toAgent(trackingToLocal(mLeftSteady.dir));
    mLeftLaserLength = LASER_LENGTH;
    if (!pointAtKeyboard(1, mLeftSteady.pos, mLeftSteady.dir, mLeftLaserLength))
    {
        mLeftPanelHit = hitPanel(mLeftSteady.pos, mLeftSteady.dir, mLeftPointerX, mLeftPointerY, mLeftLaserLength);
    }
}

// Whether a hand's laser (tracking space) is on the keyboard, which lies in front of the
// panel; if so what it is on (mKeyboardHit) and how far along. A hand dragging the keyboard
// by its handle carries it along its laser, the right stick moving it nearer and resizing it.
bool LLViewerVR::pointAtKeyboard(S32 hand, const float pos[3], const float dir[3], F32& length)
{
    mKeyboardHit[hand] = LLVRKeyboard::Hit();
    if (!mKeyboardShown)
    {
        return false;
    }
    const F32 height = mKeyboardWidth * LLVRKeyboard::height() / LLVRKeyboard::WIDTH;
    if (mDragHand == hand)
    {
        const F32 step = PANEL_RATE * llmin((F32)gFrameIntervalSeconds, 0.1f);
        mDragDistance = llclamp(mDragDistance * expf(mInput.turn[1] * step), PANEL_NEAR, PANEL_FAR);
        mKeyboardWidth = llclamp(mKeyboardWidth * expf(mInput.turn[0] * step), KEYBOARD_NARROW, KEYBOARD_WIDE);
        facing(dir, mKeyboardRot);
        // The handle, near the bottom edge, stays under the laser.
        const float up_axis[3] = { 0.f, 1.f, 0.f };
        float up[3];
        rotate(mKeyboardRot, up_axis, up);
        const F32 above = (0.5f - (F32)LLVRKeyboard::HANDLE_Y / LLVRKeyboard::height()) * height;
        for (S32 i = 0; i < 3; ++i)
        {
            mKeyboardCentre[i] = pos[i] + dir[i] * mDragDistance + up[i] * above;
        }
        mKeyboardHit[hand].part = LLVRKeyboard::HANDLE;
        length = mDragDistance;
        return true;
    }
    S32 x = 0, y = 0;
    F32 along = 0.f;
    if (!hitQuad(mKeyboardCentre, mKeyboardRot, mKeyboardWidth, height, LLVRKeyboard::WIDTH, LLVRKeyboard::height(), pos, dir, x, y, along))
    {
        return false;
    }
    const LLVRKeyboard::Hit hit = mKeyboard.hitAt(x, y);
    if (hit.part == LLVRKeyboard::NONE)
    {
        return false; // the empty corners beside the handle
    }
    mKeyboardHit[hand] = hit;
    mKeyboardX[hand] = x;
    mKeyboardY[hand] = y;
    length = along;
    return true;
}

// Where a ray (tracking space) meets the UI panel: window pixels, origin bottom left, and
// the distance along the ray. Leaves the outputs alone when it misses. With only the chat
// shown, the rest of the panel lets the laser through.
bool LLViewerVR::hitPanel(const float pos[3], const float dir[3], S32& x, S32& y, F32& distance) const
{
    const LLRect window = gViewerWindow->getWindowRectRaw();
    if (!panelShown() || window.getWidth() <= 0 || window.getHeight() <= 0)
    {
        return false;
    }
    S32 px = 0, py = 0;
    F32 along = 0.f;
    const F32 height = mPanelWidth * window.getHeight() / window.getWidth(), radius = panelRadius();
    if (!(radius > 0.f ? hitCylinder(mPanelCentre, mPanelRot, mPanelWidth, height, radius, window.getWidth(), window.getHeight(), pos, dir, px, py, along)
                       : hitQuad(mPanelCentre, mPanelRot, mPanelWidth, height, window.getWidth(), window.getHeight(), pos, dir, px, py, along)))
    {
        return false;
    }
    // While a press on the panel lasts (dragging a window by its title), the whole panel
    // takes the laser: the window follows one frame behind and the laser would slip off it.
    const bool pressed = (mTriggerDown && mTriggerOnPanel) || (mGripDown && mGripOnPanel);
    if ((mChatOnly || !mPanelVisible) && !pressed
        && std::none_of(mPanelKeep.begin(), mPanelKeep.end(), [&](const LLRect& r) { return r.pointInRect(px, py); }))
    {
        return false;
    }
    x = px;
    y = py;
    distance = along;
    return true;
}

// Where a ray (tracking space) meets a quad of the given size in metres, showing an image
// of image_width x image_height pixels: image pixels, origin bottom left, and the distance.
bool LLViewerVR::hitQuad(const float centre[3], const float rot[4], F32 width, F32 height, S32 image_width, S32 image_height,
                         const float pos[3], const float dir[3], S32& x, S32& y, F32& distance)
{
    // Into the quad's own frame (x right, y up, z out of its face): it lies in z = 0.
    const float inverse[4] = { -rot[0], -rot[1], -rot[2], rot[3] };
    const float offset[3] = { pos[0] - centre[0], pos[1] - centre[1], pos[2] - centre[2] };
    float local_pos[3], local_dir[3];
    rotate(inverse, offset, local_pos);
    rotate(inverse, dir, local_dir);
    if (local_dir[2] >= -0.01f)
    {
        return false;
    }
    const F32 along = -local_pos[2] / local_dir[2];
    const F32 u = (local_pos[0] + along * local_dir[0]) / width + 0.5f;
    const F32 v = (local_pos[1] + along * local_dir[1]) / height + 0.5f;
    if (along <= 0.f || u < 0.f || u >= 1.f || v < 0.f || v >= 1.f)
    {
        return false;
    }
    x = llfloor(u * image_width);
    y = llfloor(v * image_height);
    distance = along;
    return true;
}

// Self-check of placeAhead() as placePanel() uses it: looking up and to the left, the line
// of sight meets the placed panel square on, in the middle of the window it was placed for.
void LLViewerVR::checkPlacement()
{
    const F32 yaw = 0.6f, pitch = 0.3f; // radians
    const float eye_rot[4] = { cosf(yaw / 2.f) * sinf(pitch / 2.f), sinf(yaw / 2.f) * cosf(pitch / 2.f),
                               -sinf(yaw / 2.f) * sinf(pitch / 2.f), cosf(yaw / 2.f) * cosf(pitch / 2.f) };
    const float eyes[3] = { 0.1f, 1.6f, 0.2f }, FORWARD[3] = { 0.f, 0.f, -1.f }, FACE[3] = { 0.f, 0.f, 1.f };
    const F32 width = 1.8f, height = 0.9f;
    const S32 image_width = 1000, image_height = 500, window_x = 820, window_y = 340; // the window's middle, pixels
    float centre[3], rot[4], look[3], face[3];
    placeAhead(eyes, eye_rot, 1.2f, ((F32)window_x / image_width - 0.5f) * width, ((F32)window_y / image_height - 0.5f) * height,
               centre, rot);
    rotate(eye_rot, FORWARD, look);
    rotate(rot, FACE, face);
    S32 x = 0, y = 0;
    F32 along = 0.f;
    llassert_always(hitQuad(centre, rot, width, height, image_width, image_height, eyes, look, x, y, along));
    llassert_always(abs(x - window_x) <= 1 && abs(y - window_y) <= 1 && fabsf(along - 1.2f) < 1e-3f);
    llassert_always(fabsf(face[0] + look[0]) + fabsf(face[1] + look[1]) + fabsf(face[2] + look[2]) < 1e-4f);
    // Turned up for the keyboard (liftPanel()), the window is met in its middle that much
    // higher, square on; turned back, the panel is where it was.
    const F32 lift = 0.2f;
    float up_centre[3], up_rot[4], up_look[3];
    std::copy(centre, centre + 3, up_centre);
    std::copy(rot, rot + 4, up_rot);
    turnUp(eyes, headingOf(look), lift, up_centre, up_rot);
    direction(headingOf(look), pitchOf(look) + lift, up_look);
    rotate(up_rot, FACE, face);
    llassert_always(hitQuad(up_centre, up_rot, width, height, image_width, image_height, eyes, up_look, x, y, along));
    llassert_always(abs(x - window_x) <= 1 && abs(y - window_y) <= 1 && fabsf(along - 1.2f) < 1e-3f);
    llassert_always(fabsf(face[0] + up_look[0]) + fabsf(face[1] + up_look[1]) + fabsf(face[2] + up_look[2]) < 1e-4f);
    turnUp(eyes, headingOf(look), -lift, up_centre, up_rot);
    for (S32 i = 0; i < 4; ++i)
    {
        llassert_always(fabsf(up_rot[i] - rot[i]) < 1e-5f && (i == 3 || fabsf(up_centre[i] - centre[i]) < 1e-5f));
    }
    // Bent round the eyes (and round a wider radius), the same; the window's own face, a
    // step either side of its middle along the arc, is square on to the line of sight.
    for (F32 radius : { 1.2f, 1.5f })
    {
        const F32 dx = ((F32)window_x / image_width - 0.5f) * width, dy = ((F32)window_y / image_height - 0.5f) * height;
        placeAhead(eyes, eye_rot, 1.2f, dx, dy, centre, rot, radius);
        llassert_always(hitCylinder(centre, rot, width, height, radius, image_width, image_height, eyes, look, x, y, along));
        llassert_always(abs(x - window_x) <= 1 && abs(y - window_y) <= 1 && fabsf(along - 1.2f) < 1e-3f);
        float left[3], right[3];
        panelPoint(centre, rot, radius, dx - 0.01f, dy, left);
        panelPoint(centre, rot, radius, dx + 0.01f, dy, right);
        const F32 dot = (right[0] - left[0]) * look[0] + (right[1] - left[1]) * look[1] + (right[2] - left[2]) * look[2];
        llassert_always(fabsf(dot) < 1e-4f);
    }
    // A keyboard's place as seen from the eyes comes back as it went, see followKeyboard().
    for (F32 roll : { 0.f, 0.5f, -2.f })
    {
        const F32 pose[6] = { 2.9f, -0.6f, 0.9f, 2.7f, -0.3f, roll };
        F32 back[6];
        placePose(eyes, pose, centre, rot);
        poseOf(eyes, centre, rot, back);
        for (S32 i = 0; i < 6; ++i)
        {
            llassert_always(fabsf(i == 0 || i == 3 || i == 5 ? headingChange(pose[i], back[i]) : back[i] - pose[i]) < 1e-4f);
        }
    }
    // A window off the middle of a panel tilted up leans; a keyboard under it, level, turned
    // along it leans as much (rollKeyboard()).
    {
        const float level_eyes[3] = { 0.f, 1.6f, 0.f }, up[3] = { 0.f, sinf(0.9f), -cosf(0.9f) }, local[3] = { 1.f, 0.f, 0.f };
        float panel[4], window[3], across[3], below[3], keyboard[3], keyboard_rot[4], keyboard_across[3];
        facing(up, panel);
        rotate(panel, local, across);
        for (S32 i = 0; i < 3; ++i)
        {
            window[i] = level_eyes[i] + up[i] * 1.2f - across[i] * 0.8f;
        }
        direction(headingOf(sightOf(level_eyes, window).mV), -0.5f, below);
        for (S32 i = 0; i < 3; ++i)
        {
            keyboard[i] = level_eyes[i] + below[i] * 0.8f;
        }
        facing(below, keyboard_rot);
        rotate(keyboard_rot, local, keyboard_across);
        const F32 lean = leanOf(level_eyes, window, across);
        llassert_always(fabsf(lean) > 0.3f && fabsf(leanOf(level_eyes, window, keyboard_across)) < 1e-5f
                        && fabsf(leanOf(level_eyes, keyboard, keyboard_across)) < 1e-5f);
        turnAbout(level_eyes, sightOf(level_eyes, window).mV, lean, keyboard, keyboard_rot);
        rotate(keyboard_rot, local, keyboard_across);
        llassert_always(fabsf(leanOf(level_eyes, window, keyboard_across) - lean) < 1e-4f);
    }
}

// hitQuad() for the quad bent round a cylinder as LLVRBackend::endUI() bends it: the axis
// lies `radius` out of the face from the centre, which is in the middle of the arc.
bool LLViewerVR::hitCylinder(const float centre[3], const float rot[4], F32 width, F32 height, F32 radius, S32 image_width,
                             S32 image_height, const float pos[3], const float dir[3], S32& x, S32& y, F32& distance)
{
    // Into the flat quad's frame (x right, y up, z out of its face), then onto the axis: the
    // arc's middle is at (0, 0, -radius), and it is seen from inside.
    const float inverse[4] = { -rot[0], -rot[1], -rot[2], rot[3] };
    const float offset[3] = { pos[0] - centre[0], pos[1] - centre[1], pos[2] - centre[2] };
    float p[3], d[3];
    rotate(inverse, offset, p);
    rotate(inverse, dir, d);
    p[2] -= radius;
    const F32 a = d[0] * d[0] + d[2] * d[2], b = 2.f * (p[0] * d[0] + p[2] * d[2]), c = p[0] * p[0] + p[2] * p[2] - radius * radius;
    const F32 disc = b * b - 4.f * a * c;
    if (a < 1e-6f || disc < 0.f || radius <= 0.f)
    {
        return false;
    }
    const F32 root = sqrtf(disc), angle = width / radius;
    for (F32 along : { (-b - root) / (2.f * a), (-b + root) / (2.f * a) })
    {
        const F32 hx = p[0] + along * d[0], hy = p[1] + along * d[1], hz = p[2] + along * d[2];
        const F32 u = atan2f(hx, -hz) / angle + 0.5f, v = hy / height + 0.5f;
        if (along > 0.f && u >= 0.f && u < 1.f && v >= 0.f && v < 1.f)
        {
            x = llfloor(u * image_width);
            y = llfloor(v * image_height);
            distance = along;
            return true;
        }
    }
    return false;
}

// Self-check of hitCylinder(): a panel a metre ahead bent round the eyes is met in its middle
// straight ahead, and 20 degrees to the right 20 degrees of arc along; turned to face +X, it
// is met in its middle looking along -X.
void LLViewerVR::checkCurve()
{
    llassert_always(withoutWeekday(L"dddd, MMMM d, yyyy") == L"MMMM d, yyyy" && withoutWeekday(L"d MMMM yyyy dddd") == L"d MMMM yyyy"
                    && withoutWeekday(L"yyyy. MMMM d., dddd") == L"yyyy. MMMM d." && withoutWeekday(L"d. MMMM yyyy") == L"d. MMMM yyyy"); // clockText()
    const float rot[4] = { 0.f, 0.f, 0.f, 1.f }, eyes[3] = { 0.f, 0.f, 0.f };
    const float centre[3] = { 0.f, 0.f, -1.f }, ahead[3] = { 0.f, 0.f, -1.f };
    const F32 width = 1.8f, height = 0.9f, a = 20.f * DEG_TO_RAD;
    const S32 image_width = 1800, image_height = 900; // 1000 pixels a radian of arc
    S32 x = 0, y = 0;
    F32 along = 0.f;
    llassert_always(hitCylinder(centre, rot, width, height, 1.f, image_width, image_height, eyes, ahead, x, y, along));
    llassert_always(abs(x - 900) <= 1 && abs(y - 450) <= 1 && fabsf(along - 1.f) < 1e-4f);
    const float right[3] = { sinf(a), 0.f, -cosf(a) };
    llassert_always(hitCylinder(centre, rot, width, height, 1.f, image_width, image_height, eyes, right, x, y, along));
    llassert_always(abs(x - (900 + ll_round(a * 1000.f))) <= 1 && abs(y - 450) <= 1 && fabsf(along - 1.f) < 1e-4f);
    const float turned[4] = { 0.f, sinf(F_PI_BY_TWO / 2.f), 0.f, cosf(F_PI_BY_TWO / 2.f) }; // +90 deg about +Y: faces +X
    const float side[3] = { -1.f, 0.f, 0.f };
    llassert_always(hitCylinder(side, turned, width, height, 1.f, image_width, image_height, eyes, side, x, y, along));
    llassert_always(abs(x - 900) <= 1 && abs(y - 450) <= 1 && fabsf(along - 1.f) < 1e-4f);
}

// Steadies a hand's pointing pose against tremor, which made the laser land on neighbouring
// keys: an adaptive low-pass (the 1-euro filter) that follows slowly while the hand is
// nearly still and at once when it swings.
void LLViewerVR::steady(SteadyPose& s, const float pos[3], const float rot[4], F32 dt)
{
    const float forward[3] = { 0.f, 0.f, -1.f };
    float dir[3];
    rotate(rot, forward, dir);
    if (!s.valid)
    {
        s.valid = true;
        s.speed = 0.f;
        std::copy(pos, pos + 3, s.pos);
        std::copy(dir, dir + 3, s.dir);
        return;
    }
    dt = llclamp(dt, 0.001f, 0.1f);
    const F32 cosine = llclamp(dir[0] * s.dir[0] + dir[1] * s.dir[1] + dir[2] * s.dir[2], -1.f, 1.f);
    s.speed += (acosf(cosine) / dt - s.speed) * lowPass(STEADY_SPEED_CUTOFF, dt); // radians per second
    const F32 share = lowPass(STEADY_MIN_CUTOFF + STEADY_BETA * s.speed, dt);
    F32 length = 0.f;
    for (S32 i = 0; i < 3; ++i)
    {
        s.pos[i] += (pos[i] - s.pos[i]) * share;
        s.dir[i] += (dir[i] - s.dir[i]) * share;
        length += s.dir[i] * s.dir[i];
    }
    length = sqrtf(length);
    for (S32 i = 0; i < 3; ++i)
    {
        s.dir[i] = length > 0.01f ? s.dir[i] / length : dir[i]; // short only if the hand turned right round in a frame
    }
}

// Self-check of steady(), the figures quoted at STEADY_BETA: runs once when VR is switched on.
void LLViewerVR::checkSteady()
{
    const float pos[3] = { 0.f, 0.f, 0.f };
    auto yawed = [](F32 degrees, float q[4]) // about +Y
    {
        const F32 half = degrees * DEG_TO_RAD / 2.f;
        q[0] = q[2] = 0.f;
        q[1] = sinf(half);
        q[3] = cosf(half);
    };
    auto off = [](const SteadyPose& s, F32 degrees) // how far the steadied laser is from that heading
    {
        return fabsf(atan2f(-s.dir[0], -s.dir[2]) * RAD_TO_DEG - degrees);
    };
    SteadyPose s;
    float q[4];
    F32 tremor = 0.f;
    for (S32 frame = 0; frame < 70; ++frame)
    {
        yawed(frame % 2 ? 0.5f : -0.5f, q);
        steady(s, pos, q, 1.f / 30.f);
        if (frame >= 60)
        {
            tremor = llmax(tremor, off(s, 0.f));
        }
    }
    llassert_always(tremor < 0.12f);
    yawed(30.f, q);
    for (S32 frame = 0; frame < 10; ++frame)
    {
        steady(s, pos, q, 1.f / 30.f);
    }
    llassert_always(off(s, 30.f) < 0.1f);
}

void LLViewerVR::overridePickRay(LLVector3& start, LLVector3& end, F32 depth) const
{
    // Also while it points at the panel: a click on an empty part of the panel falls
    // through to the world, and the laser is what the user sees passing through there.
    if (mLaserValid)
    {
        start = mLaserStart;
        end = mLaserStart + mLaserDir * depth;
    }
}

// Draws the laser into the eye that has just been rendered, over everything else.
void LLViewerVR::drawLaser(const LLVector3& start, const LLVector3& dir, F32 length)
{
    const LLColor4 colour = laserColour();
    gViewerWindow->setup3DRender(); // this eye's matrices; render_ui() left its own behind
    LLGLSUIDefault gls_ui;
    gGL.setSceneBlendType(LLRender::BT_ALPHA);
    gUIProgram.bind();
    gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.begin(LLRender::LINES);
    gGL.color4fv(colour.mV);
    gGL.vertex3fv(start.mV);
    gGL.vertex3fv((start + dir * length).mV);
    gGL.end();
    gGL.flush();
    gUIProgram.unbind();
}

// Closes the comfort vignette in while the view moves or turns by itself: walking, flying,
// riding, the zoom camera, smooth turning. Measured on the view rather than on the sticks,
// so whatever moves it counts; the head's own movement is not part of it.
void LLViewerVR::updateVignette(F32 yaw)
{
    const F32 dt = mMotionTimer.getElapsedTimeAndResetF32();
    const LLVector3 avatar = gAgent.getPositionAgent();
    F32 target = 0.f;
    if (mMotionValid && dt > 0.f)
    {
        const LLVector3 delta = mBaseOrigin - mMotionOrigin;
        // Jumps are judged on the avatar, not the view: the zoom camera alone moves the view
        // metres in a frame when its focus is far.
        const F32 stepped = (avatar - mMotionAvatar).length();
        const F32 turned = headingChange(mMotionYaw, yaw);
        const bool jumped = isJump(stepped, mMotionSpeed, dt);
        mMotionSpeed = stepped / dt; // even over a jump, so fast motion blinks once at most
        if (mFirstPerson != mMotionFirstPerson || jumped || fabsf(turned) > VIGNETTE_TURN_JUMP)
        {
            blink(); // a teleport, a region crossing, the zoom starting or ending: no motion, a jump
            LL_INFOS("VR") << "Blink over a jump: " << stepped << " m, " << turned << " rad, eyes view " << mMotionFirstPerson
                           << " to " << mFirstPerson << LL_ENDL;
        }
        else
        {
            const F32 level = sqrtf(delta.mV[VX] * delta.mV[VX] + delta.mV[VY] * delta.mV[VY]);
            target = vignetteTarget(level / dt, fabsf(delta.mV[VZ]) / dt, mSnapped ? 0.f : turned / dt);
        }
    }
    target = holdPeak(target, mVignetteHeld, mVignetteHeldFor, dt);
    mSnapped = false;
    mBlink = llmax(0.f, mBlink - llmin(dt, 0.05f) / BLINK_TIME); // at least a few frames, however long the jump took
    mMotionValid = true;
    mMotionFirstPerson = mFirstPerson;
    mMotionOrigin = mBaseOrigin;
    mMotionAvatar = avatar;
    mMotionYaw = yaw;
    const F32 step = llmin(dt, 0.1f) / (target > mVignette ? VIGNETTE_IN : VIGNETTE_OUT);
    mVignette = target > mVignette ? llmin(target, mVignette + step) : llmax(target, mVignette - step);
}

// Draws the comfort vignette into the eye just rendered: dark all round the line of sight,
// hiding the edges of the view, where motion is felt most. Fully open it lies just past the
// image's farthest corner; it closes in to the size its setting gives.
void LLViewerVR::drawVignette()
{
    static LLCachedControl<S32> level(gSavedSettings, "CosyVRVignette", 2);
    if (level < 1 || mVignette <= 0.f)
    {
        return;
    }
    const S32 size = llmin((S32)level, 3) - 1;
    const F32* tan = mEyes[mEye].tan_fov; // left, right, up, down
    const LLRect view = gViewerWindow->getWorldViewRectRaw();
    const F32 corner = sqrtf(llmax(tan[0] * tan[0], tan[1] * tan[1]) + llmax(tan[2] * tan[2], tan[3] * tan[3]));
    const F32 clear = tanf(VIGNETTE_CLEAR[size] * DEG_TO_RAD), black = tanf(VIGNETTE_BLACK[size] * DEG_TO_RAD);
    const F32 inner = corner + (clear - corner) * mVignette;
    const F32 radii[3] = { inner, inner + black - clear, llmax(inner + black - clear, corner) + 1.f }; // tangents
    const F32 alphas[3] = { 0.f, 1.f, 1.f };
    auto vertex = [&](S32 ring, F32 angle)
    {
        gGL.color4f(0.f, 0.f, 0.f, alphas[ring]);
        gGL.vertex2f(view.mLeft + (radii[ring] * cosf(angle) - tan[0]) / (tan[1] - tan[0]) * view.getWidth(),
                     view.mBottom + (radii[ring] * sinf(angle) - tan[3]) / (tan[2] - tan[3]) * view.getHeight());
    };

    gViewerWindow->setup2DRender(); // window pixels
    LLGLSUIDefault gls_ui;
    gGL.setSceneBlendType(LLRender::BT_ALPHA);
    gUIProgram.bind();
    gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.begin(LLRender::TRIANGLES);
    const S32 STEPS = 48;
    for (S32 i = 0; i < STEPS; ++i)
    {
        const F32 a0 = F_TWO_PI * i / STEPS, a1 = F_TWO_PI * (i + 1) / STEPS;
        for (S32 ring = 0; ring < 2; ++ring) // the feathered edge, then black out past the corners
        {
            vertex(ring, a0);
            vertex(ring + 1, a0);
            vertex(ring + 1, a1);
            vertex(ring, a0);
            vertex(ring + 1, a1);
            vertex(ring, a1);
        }
    }
    gGL.end();
    gGL.flush();
    gUIProgram.unbind();
}

// CosyVRBlink: the view goes black and fades back in over a jump (a snap turn, a teleport),
// which the eyes take far better than the jump itself.
void LLViewerVR::blink()
{
    static LLCachedControl<bool> on(gSavedSettings, "CosyVRBlink", true);
    if (on)
    {
        mBlink = 1.f;
    }
}

void LLViewerVR::drawBlink()
{
    if (mBlink <= 0.f)
    {
        return;
    }
    const LLRect view = gViewerWindow->getWorldViewRectRaw();
    gViewerWindow->setup2DRender();
    LLGLSUIDefault gls_ui;
    gGL.setSceneBlendType(LLRender::BT_ALPHA);
    gUIProgram.bind();
    gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    gl_rect_2d(view.mLeft, view.mTop, view.mRight, view.mBottom, LLColor4(0.f, 0.f, 0.f, mBlink));
    gGL.flush();
    gUIProgram.unbind();
}

// Vibrates a hand (0 the pointing one) unless CosyVRHaptics is off.
void LLViewerVR::buzz(S32 hand, F32 amplitude, F32 seconds)
{
    static LLCachedControl<bool> haptics(gSavedSettings, "CosyVRHaptics", true);
    static LLCachedControl<bool> left_handed(gSavedSettings, "CosyVRLeftHanded", false);
    if (haptics)
    {
        mBackend.vibrate(left_handed ? 1 - hand : hand, amplitude, seconds);
    }
}

// X held, or the wrist menu: where the head is now, facing where it faces, becomes straight
// ahead. The panel and keyboard follow once the new poses are in, see beginEye().
void LLViewerVR::recenter()
{
    mBackend.recenter();
    buzz(1, 0.5f, 0.05f);
}

// CosyVRPanelFollow: once the eyes turn well away from the panel, it glides back in front of
// them, square on, at its distance.
void LLViewerVR::followPanel()
{
    static LLCachedControl<bool> follow(gSavedSettings, "CosyVRPanelFollow", false);
    // On a hidden panel, the windows shown on it follow too (the settings did not).
    const LLFloater* popped = !mPanelVisible ? poppedAnchor() : nullptr;
    if (!follow || !(mPanelVisible || popped) || mGrabbing || mTitleDrag || mEye < 0)
    {
        mPanelFollowing = false;
        return;
    }
    // With only the chat shown, the conversation window comes in front of the eyes, not the
    // panel's middle, which left the window off to the side; on a hidden panel, the newest
    // window shown on it.
    F32 dx = 0.f, dy = 0.f;
    windowOffset(mChatOnly ? chatFloater() : popped, dx, dy);
    const float FORWARD[3] = { 0.f, 0.f, -1.f };
    const F32 radius = panelRadius();
    float eyes[3], look[3], centre[3], rot[4], seen[3];
    for (S32 i = 0; i < 3; ++i)
    {
        eyes[i] = (mEyes[0].pos[i] + mEyes[1].pos[i]) / 2.f;
    }
    rotate(mEyes[0].rot, FORWARD, look);
    // Where it goes: square on in front of the eyes, but with the keyboard up no lower than the
    // panel would go up to there to show the window above it (clearKeyboard()). With a look
    // down, it went down, up over the keyboard, then down again with the look (Sinan: the gap
    // kept changing).
    placeAhead(eyes, mEyes[0].rot, mPanelDistance, dx, dy, centre, rot, radius);
    if (const LLView* typed = mKeyboardShown && mDragHand < 0 ? mKeyboardWindow.get() : nullptr)
    {
        float keyboard_centre[3], keyboard_rot[4], there[3];
        F32 raise = 0.f, lift = 0.f, heading = 0.f;
        const F32 most = keyboardPlace(typed, centre, rot, keyboard_centre, keyboard_rot, raise);
        clearance(typed, centre, rot, most, keyboard_centre, keyboard_rot, lift, heading);
        turnUp(eyes, heading, lift, centre, rot);
        panelPoint(centre, rot, radius, dx, dy, there);
        const LLVector3 to_there = sightOf(eyes, there);
        std::copy(to_there.mV, to_there.mV + 3, look);
    }
    panelPoint(mPanelCentre, mPanelRot, radius, dx, dy, seen);
    LLVector3 to_panel(seen[0] - eyes[0], seen[1] - eyes[1], seen[2] - eyes[2]);
    to_panel.normalize();
    const F32 cosine = to_panel.mV[0] * look[0] + to_panel.mV[1] * look[1] + to_panel.mV[2] * look[2];
    F32 away = PANEL_FOLLOW_AWAY;
    if (mPanelVisible && !mChatOnly)
    {
        const F32 half = radius > 0.f ? mPanelWidth / (2.f * radius) : atanf(mPanelWidth / (2.f * mPanelDistance));
        away = llclamp(half + PANEL_FOLLOW_PAST_EDGE, PANEL_FOLLOW_AWAY, F_PI_BY_TWO);
    }
    if (cosine < cosf(away) && !mPanelFollowing)
    {
        mPanelFollowing = true;
        followKeyboard(); // from where it is under the window before the panel moves: it fell behind by the first step
    }
    if (!mPanelFollowing)
    {
        return;
    }
    mLift = mLiftTo = 0.f; // it goes elsewhere: see liftPanel()
    const F32 share = lowPass(PANEL_FOLLOW_RATE, llmin((F32)gFrameIntervalSeconds, 0.1f));
    const F32 same_way = mPanelRot[0] * rot[0] + mPanelRot[1] * rot[1] + mPanelRot[2] * rot[2] + mPanelRot[3] * rot[3] < 0.f ? -1.f : 1.f;
    F32 length = 0.f;
    for (S32 i = 0; i < 4; ++i)
    {
        if (i < 3)
        {
            mPanelCentre[i] += (centre[i] - mPanelCentre[i]) * share;
        }
        mPanelRot[i] += (same_way * rot[i] - mPanelRot[i]) * share;
        length += mPanelRot[i] * mPanelRot[i];
    }
    length = sqrtf(length);
    for (F32& part : mPanelRot)
    {
        part /= length;
    }
    if (cosine > cosf(PANEL_FOLLOW_NEAR))
    {
        mPanelFollowing = false;
    }
}

// The teleport arc (A held, in place of the laser): thrown from the hand along the laser,
// falling as a ball would. It lands on the ground or on the top of an object; on too steep a
// face, or where RLVa does not let the avatar go, it does not.
void LLViewerVR::updateArc(const float pos[3], const float dir[3])
{
    mArcAiming = true;
    mArcValid = false;
    mArc.clear();
    const LLVector3 from = mBaseOrigin + toAgent(trackingToLocal(pos));
    const LLVector3 velocity = toAgent(trackingToLocal(dir)) * ARC_SPEED;
    LLWorld* world = LLWorld::getInstance();
    LLVector3 point = from;
    mArc.push_back(point);
    for (S32 step = 1; step <= ARC_STEPS; ++step)
    {
        const F32 t = ARC_STEP * step;
        LLVector3 next = from + velocity * t - LLVector3::z_axis * (0.5f * ARC_GRAVITY * t * t);
        LLVector4a start, end, hit, normal;
        start.load3(point.mV);
        end.load3(next.mV);
        S32 face = -1;
        if (gPipeline.lineSegmentIntersectInWorld(start, end, false, false, true, false, &face, nullptr, nullptr, &hit, nullptr, &normal))
        {
            next.set(hit.getF32ptr());
            LLVector3 up(normal.getF32ptr());
            up.normalize();
            mArc.push_back(next);
            mArcValid = up.mV[VZ] > ARC_FLAT; // a wall or a steep roof stops the throw without a landing
            mArcTarget = next;
            break;
        }
        const F32 ground = world->resolveLandHeightAgent(next);
        if (next.mV[VZ] <= ground)
        {
            // Back along the step to where it went into the ground.
            const F32 above = llmax(0.f, point.mV[VZ] - world->resolveLandHeightAgent(point)), below = ground - next.mV[VZ];
            next = point + (next - point) * (above + below > 0.f ? above / (above + below) : 1.f);
            next.mV[VZ] = world->resolveLandHeightAgent(next);
            mArc.push_back(next);
            mArcValid = true;
            mArcTarget = next;
            break;
        }
        mArc.push_back(next);
        point = next;
    }
    if (mArcValid && RlvActions::isRlvEnabled() && !RlvActions::canTeleportToLocal(gAgent.getPosGlobalFromAgent(mArcTarget)))
    {
        mArcValid = false;
    }
}

void LLViewerVR::drawArc()
{
    if (!mArcAiming || mArc.size() < 2)
    {
        return;
    }
    LLColor4 colour = laserColour();
    if (!mArcValid)
    {
        colour.setVec(0.6f, 0.6f, 0.6f, colour.mV[VALPHA]); // nowhere to land
    }
    gViewerWindow->setup3DRender();
    LLGLSUIDefault gls_ui;
    gGL.setSceneBlendType(LLRender::BT_ALPHA);
    gUIProgram.bind();
    gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.begin(LLRender::LINES);
    gGL.color4fv(colour.mV);
    for (size_t i = 1; i < mArc.size(); ++i)
    {
        gGL.vertex3fv(mArc[i - 1].mV);
        gGL.vertex3fv(mArc[i].mV);
    }
    if (mArcValid)
    {
        const S32 STEPS = 32;
        const LLVector3 centre = mArcTarget + LLVector3::z_axis * 0.03f;
        for (S32 i = 0; i < STEPS; ++i)
        {
            const F32 a0 = F_TWO_PI * i / STEPS, a1 = F_TWO_PI * (i + 1) / STEPS;
            gGL.vertex3fv((centre + LLVector3(cosf(a0), sinf(a0), 0.f) * ARC_RING).mV);
            gGL.vertex3fv((centre + LLVector3(cosf(a1), sinf(a1), 0.f) * ARC_RING).mV);
        }
    }
    gGL.end();
    gGL.flush();
    gUIProgram.unbind();
}

// Where the hands are: each controller's model (see ControllerModel), or a small box behind
// where its laser leaves it.
void LLViewerVR::drawControllers()
{
    const F32 HALF[3] = { 0.018f, 0.015f, 0.055f }; // metres along the controller's right, up and forward
    const float RIGHT[3] = { 1.f, 0.f, 0.f }, UP[3] = { 0.f, 1.f, 0.f }, FORWARD[3] = { 0.f, 0.f, -1.f };
    static LLCachedControl<bool> left_handed(gSavedSettings, "CosyVRLeftHanded", false);
    static LLCachedControl<bool> show(gSavedSettings, "CosyVRShowControllers", true);
    if (!show)
    {
        return; // the lasers alone
    }
    gViewerWindow->setup3DRender();
    LLGLSUIDefault gls_ui;
    LLGLEnable cull(GL_CULL_FACE); // closed shapes: the faces turned to the eye alone draw them
    // A model is not convex: it needs depth for itself. The scene's depth is not in this
    // image, so start from empty depth; nothing drawn after the controllers uses it.
    LLGLDepthTest depth(GL_TRUE, GL_TRUE, GL_LEQUAL);
    glClear(GL_DEPTH_BUFFER_BIT);
    gGL.setSceneBlendType(LLRender::BT_ALPHA);
    gGL.matrixMode(LLRender::MM_MODELVIEW);
    gUIProgram.bind();
    for (S32 hand = 0; hand < 2; ++hand)
    {
        if (!(hand ? mInput.left_aim_valid : mInput.aim_valid))
        {
            continue;
        }
        const float* rot = hand ? mInput.left_aim_rot : mInput.aim_rot;
        float r[3], u[3], f[3];
        rotate(rot, RIGHT, r);
        rotate(rot, UP, u);
        rotate(rot, FORWARD, f);
        const LLVector3 axes[3] = { toAgent(trackingToLocal(r)), toAgent(trackingToLocal(u)), toAgent(trackingToLocal(f)) };
        const LLVector3 origin = mBaseOrigin + toAgent(trackingToLocal(hand ? mInput.left_aim_pos : mInput.aim_pos));

        const S32 side = left_handed ? 1 - hand : hand; // the physical controller: hands are swapped in input
        if (!sControllerModels[side])
        {
            sControllerModels[side] = loadControllerModel(side);
        }
        const ControllerModel& model = *sControllerModels[side];
        if (!model.indices.empty())
        {
            // Model space is the aim pose's: x right, y up, z back (against the laser).
            const LLVector3 back = -axes[2];
            const GLfloat matrix[16] = { axes[0].mV[VX], axes[0].mV[VY], axes[0].mV[VZ], 0.f,
                                         axes[1].mV[VX], axes[1].mV[VY], axes[1].mV[VZ], 0.f,
                                         back.mV[VX], back.mV[VY], back.mV[VZ], 0.f,
                                         origin.mV[VX], origin.mV[VY], origin.mV[VZ], 1.f };
            gGL.pushMatrix();
            gGL.multMatrix(matrix);
            if (model.texture)
            {
                gGL.getTexUnit(0)->bind(model.texture);
            }
            else
            {
                gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
            }
            // shortcut: immediate mode, some 17000 vertices a hand an eye; a vertex buffer if it costs frames.
            gGL.begin(LLRender::TRIANGLES);
            for (U32 index : model.indices)
            {
                // Lit from above: the normal's height in the world.
                const LLVector3& n = model.normals[index];
                const F32 up = n.mV[VX] * axes[0].mV[VZ] + n.mV[VY] * axes[1].mV[VZ] + n.mV[VZ] * back.mV[VZ];
                const F32 shade = model.texture ? 0.6f + 0.4f * llmax(up, 0.f) : 0.3f + 0.3f * llmax(up, 0.f);
                gGL.color4f(shade, shade, shade, 1.f);
                gGL.texCoord2fv(model.uvs[index].mV);
                gGL.vertex3fv(model.positions[index].mV);
            }
            gGL.end();
            gGL.popMatrix();
            continue;
        }

        gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
        gGL.begin(LLRender::TRIANGLES);
        const LLVector3 centre = origin - axes[2] * 0.06f;
        for (S32 axis = 0; axis < 3; ++axis)
        {
            for (F32 sign : { -1.f, 1.f })
            {
                // Corners in this order (a x b = the outward normal) wind counter-clockwise seen from outside.
                const LLVector3 n = axes[axis] * sign, a = axes[(axis + 1) % 3], b = n % a;
                const LLVector3 face = centre + n * HALF[axis];
                const LLVector3 da = a * HALF[(axis + 1) % 3], db = b * HALF[(axis + 2) % 3];
                const F32 shade = 0.2f + 0.14f * (n.mV[VZ] + 1.f); // lit from above
                gGL.color4f(shade, shade, shade * 1.1f, 1.f);
                const LLVector3 corners[4] = { face - da - db, face + da - db, face + da + db, face - da + db };
                for (S32 i : { 0, 1, 2, 0, 2, 3 })
                {
                    gGL.vertex3fv(corners[i].mV);
                }
            }
        }
        gGL.end();
    }
    gGL.flush();
    gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    gUIProgram.unbind();
}

// The wrist menu shows while the other hand's controller is held up in view with its face
// turned to the eyes, as one looks at a watch; it rides just over the controller. Not while
// typing, when that hand points at the keyboard.
void LLViewerVR::updateWrist()
{
    mWristX = -1; // until pointAtWrist() finds the laser on it
    if (!mInput.left_aim_valid || mKeyboardShown || mGrabLong)
    {
        mWristShown = false;
        mWristItem = -1;
        return;
    }
    const float FORWARD[3] = { 0.f, 0.f, -1.f }, UP[3] = { 0.f, 1.f, 0.f };
    float eyes[3], look[3], up[3];
    for (S32 i = 0; i < 3; ++i)
    {
        eyes[i] = (mEyes[0].pos[i] + mEyes[1].pos[i]) / 2.f;
    }
    rotate(mEyes[0].rot, FORWARD, look);
    rotate(mInput.left_aim_rot, UP, up);
    const float* hand = mInput.left_aim_pos;
    LLVector3 to_hand(hand[0] - eyes[0], hand[1] - eyes[1], hand[2] - eyes[2]);
    const F32 distance = to_hand.normalize();
    const F32 seen = look[0] * to_hand.mV[0] + look[1] * to_hand.mV[1] + look[2] * to_hand.mV[2];
    const F32 facing_eyes = -(up[0] * to_hand.mV[0] + up[1] * to_hand.mV[1] + up[2] * to_hand.mV[2]);
    mWristShown = distance < WRIST_REACH && (mWristShown ? seen > cosf(WRIST_KEPT) && facing_eyes > WRIST_STILL_FACING
                                                          : seen > cosf(WRIST_SEEN) && facing_eyes > WRIST_FACING);
    if (!mWristShown)
    {
        mWristItem = -1;
        return;
    }
    float dir[3];
    for (S32 i = 0; i < 3; ++i)
    {
        mWristCentre[i] = hand[i] + up[i] * 0.07f;
        dir[i] = mWristCentre[i] - eyes[i];
    }
    facing(dir, mWristRot); // square on to the eyes
}

bool LLViewerVR::pointAtWrist(const float pos[3], const float dir[3], F32& length)
{
    mWristItem = -1;
    S32 x = 0, y = 0;
    F32 along = 0.f;
    if (!mWristShown || !hitQuad(mWristCentre, mWristRot, WRIST_SIZE, WRIST_SIZE * WRIST_HEIGHT / WRIST_WIDTH,
                                 WRIST_WIDTH, WRIST_HEIGHT, pos, dir, x, y, along))
    {
        return false;
    }
    for (S32 item = 0; item < WRIST_ITEMS; ++item)
    {
        if (wristItemRect(item).pointInRect(x, y))
        {
            mWristItem = item;
        }
    }
    mWristX = x;
    mWristY = y;
    length = along;
    return true;
}

void LLViewerVR::drawWrist(ShotLayer* shot)
{
    if (!mBackend.beginUI(LLVRBackend::UI_WRIST, WRIST_WIDTH, WRIST_HEIGHT))
    {
        return;
    }
    GLint viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);
    glViewport(0, 0, WRIST_WIDTH, WRIST_HEIGHT);
    gGL.setColorMask(true, true);
    glClearColor(0.f, 0.f, 0.f, 0.f);
    glClear(GL_COLOR_BUFFER_BIT);
    {
        LLGLSUIDefault gls_ui;
        gl_state_for_2d(WRIST_WIDTH, WRIST_HEIGHT);
        gGLCoverageAlpha = true; // see drawKeyboard()
        gGL.blendFunc(LLRender::BF_SOURCE_ALPHA, LLRender::BF_ONE_MINUS_SOURCE_ALPHA);
        gUIProgram.bind();
        gl_rect_2d(0, WRIST_HEIGHT, WRIST_WIDTH, 0, LLColor4(0.09f, 0.1f, 0.12f, 0.94f));
        const bool sitting = isAgentAvatarValid() && gAgentAvatarp->isSitting();
        for (S32 item = 0; item < WRIST_ITEMS; ++item)
        {
            const LLRect r = wristItemRect(item);
            gl_rect_2d(r, item == mWristItem ? LLColor4(0.28f, 0.47f, 0.82f, 1.f) : LLColor4(0.2f, 0.22f, 0.26f, 1.f));
            const char* key = WRIST_TEXTS[item];
            if (item == 5)
            {
                key = sitting ? "wrist_stand" : gAgent.getFlying() ? "wrist_land" : "wrist_fly";
            }
            wristText(LLVRLanguage::text(key), r);
        }
        wristText(clockText(), LLRect(0, WRIST_HEIGHT, WRIST_WIDTH, WRIST_KEYS - 8));
        if (mWristX >= 0) // the laser is on it
        {
            gl_rect_2d(mWristX - 6, mWristY + 6, mWristX + 6, mWristY - 6, LLColor4::black);
            gl_rect_2d(mWristX - 4, mWristY + 4, mWristX + 4, mWristY - 4, LLColor4::white);
        }
        gGL.flush();
        gUIProgram.unbind();
        gGLCoverageAlpha = false;
        gGL.blendFunc(LLRender::BF_SOURCE_ALPHA, LLRender::BF_ONE_MINUS_SOURCE_ALPHA);
    }
    gGL.setColorMask(true, false);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    const F32 height_m = WRIST_SIZE * WRIST_HEIGHT / WRIST_WIDTH;
    if (shot && mBackend.readUI(shot->rgba, shot->width, shot->height))
    {
        std::copy(mWristCentre, mWristCentre + 3, shot->centre);
        std::copy(mWristRot, mWristRot + 4, shot->rot);
        shot->width_m = WRIST_SIZE;
        shot->height_m = height_m;
    }
    mBackend.endUI(mWristCentre, mWristRot, WRIST_SIZE, height_m);
}

std::string LLViewerVR::clockText()
{
    static SYSTEMTIME shown = {};
    static std::string text;
    SYSTEMTIME now;
    GetLocalTime(&now);
    now.wMilliseconds = 0;
    if (memcmp(&now, &shown, sizeof(now)) != 0) // once a second, not every frame
    {
        shown = now;
        // The date in CosyVR's language, as the buttons under it: the way the user's Windows writes it
        // when that is in the same language, else the way that language does.
        const std::wstring language = ll_convert<std::wstring>(LLVRLanguage::current().code);
        wchar_t own[10] = L"", pattern[80] = L"", date[80] = L"", time[80] = L"";
        GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SISO639LANGNAME, own, (int)std::size(own));
        const wchar_t* locale = language == own ? LOCALE_NAME_USER_DEFAULT : language.c_str();
        GetLocaleInfoEx(locale, LOCALE_SLONGDATE, pattern, (int)std::size(pattern));
        GetDateFormatEx(locale, 0, &now, withoutWeekday(pattern).c_str(), date, (int)std::size(date), nullptr);
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &now, nullptr, time, (int)std::size(time));
        text = ll_convert_wide_to_string(date) + ", " + ll_convert_wide_to_string(time);
    }
    return text;
}

// Trigger on a wrist menu item.
void LLViewerVR::pressWrist()
{
    switch (mWristItem)
    {
    case 0: // the whole panel, or none
        // From the chat alone the panel stays where it is, as it does the other way (the menu
        // button): placed anew, the conversation window jumped aside to its spot on the panel.
        if (!mPanelVisible)
        {
            bringUpPanel();
        }
        mPanelVisible = mChatOnly ? true : !mPanelVisible;
        mChatOnly = false;
        break;
    case 1: // the chat alone, or none
        if (mPanelVisible && mChatOnly)
        {
            mPanelVisible = mChatOnly = false;
        }
        else
        {
            mPanelVisible = mChatOnly = true;
            showChat();
            centreChat();
            placePanel(chatFloater());
        }
        break;
    case 2: // the settings, or none, as the two above
        if (LLFloater* settings = LLFloaterReg::findInstance("cosyvr_settings"); settings && settings->isShown())
        {
            settings->closeFloater();
            break;
        }
        showSettings();
        // In front of the eyes on the whole panel only with no conversation window there to
        // stand beside (settingsOpened()): placed round the settings, the panel left the
        // conversation off to the left (Sinan).
        if (!mChatOnly && !(mPanelVisible && chatFloater()))
        {
            placePanel(LLFloaterReg::findInstance("cosyvr_settings"));
        }
        break;
    case 3:
        requestScreenshot(true);
        break;
    case 4:
        recenter();
        break;
    case 5:
        if (isAgentAvatarValid() && gAgentAvatarp->isSitting())
        {
            gAgent.standUp();
        }
        else
        {
            gAgent.setFlying(!gAgent.getFlying());
        }
        break;
    default:
        return;
    }
    buzz(0, PRESS_STRENGTH, PRESS_TIME);
}

// CosyVRVRGraphics: lighter graphics while in VR. Every eye is a frame of its own, and the frame
// rate is what comfort rests on most. Set as unsaved values: what is saved stays the user's
// own settings, even if the viewer goes down in VR, and they come back as VR is switched off.
// Called every frame in VR, so that switching the setting takes effect at once.
void LLViewerVR::applyGraphics(bool in_vr)
{
    struct Cap { const char* name; F32 most; };
    static const Cap CAPS[] = { { "RenderShadowDetail", 0.f }, { "RenderScreenSpaceReflections", 0.f },
                                { "RenderDepthOfField", 0.f }, { "RenderMirrors", 0.f },
                                { "RenderFarClip", 96.f }, { "RenderAvatarMaxNonImpostors", 8.f } };
    static LLCachedControl<bool> lighter(gSavedSettings, "CosyVRVRGraphics", true);
    const bool vr = in_vr && lighter;
    if (vr == mGraphicsApplied)
    {
        return;
    }
    mGraphicsApplied = vr;
    for (const Cap& cap : CAPS)
    {
        LLPointer<LLControlVariable> control = gSavedSettings.getControl(cap.name);
        if (!control)
        {
            continue;
        }
        if (!vr)
        {
            control->setValue(control->getSaveValue(), true); // drops the unsaved value
        }
        else if (control->getValue().asReal() > cap.most)
        {
            const LLSD capped = control->type() == TYPE_BOOLEAN ? LLSD(false)
                              : control->type() == TYPE_F32 ? LLSD(cap.most) : LLSD((S32)cap.most);
            control->setValue(capped, false);
        }
    }
    LL_INFOS("VR") << (vr ? "Lighter VR graphics on" : "Lighter VR graphics off, the user's own back") << LL_ENDL;
}

bool LLViewerVR::measureHeight(F32& body_height)
{
    F32 eyes = 0.f;
    if (!mBackend.isInitialized() || !mBackend.eyeHeight(eyes) || eyes < 0.8f || eyes > 2.3f)
    {
        return false;
    }
    body_height = eyes + EYES_BELOW_TOP;
    gSavedSettings.setF32("CosyVRBodyHeight", body_height);
    LL_INFOS("VR") << "Measured: eyes " << eyes << " m above the floor" << LL_ENDL;
    return true;
}

F32 LLViewerVR::panelRadius() const
{
    // Bent round the eyes at its distance; not past a half turn, however near and wide. In
    // every mode (Sinan: set curved, a flat window means nothing): a window shown alone stays
    // square on to the eyes, the panel being turned round the eyes to it (placeAlong()).
    static LLCachedControl<bool> curved(gSavedSettings, "CosyVRCurvedPanel", true);
    return curved && mBackend.canCurve() ? llmax(mPanelDistance, mPanelWidth / 3.f) : 0.f;
}

// Draws the HUD attachments and the flat UI into the panel image instead of the window.
void LLViewerVR::drawPanel(ShotLayer* shot)
{
    const LLRect window = gViewerWindow->getWindowRectRaw();
    const S32 width = window.getWidth(), height = window.getHeight();
    if (!mBackend.beginUI(LLVRBackend::UI_PANEL, width, height))
    {
        return;
    }
    gGL.setColorMask(true, true); // alpha is what lets the world show through the empty parts
    {
        LLGLDepthTest depth(GL_TRUE, GL_TRUE);
        glClearColor(0.f, 0.f, 0.f, 0.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);

    // HUD attachments belong to the flat screen like the UI does: render_ui() leaves them
    // out of the eye images, where they ended up at the edge of the field of view.
    GLint target = 0, after = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
    gViewerWindow->setup3DRender();
    if (mPanelVisible && !mChatOnly) // the chat alone means the chat alone
    {
        gGLCoverageAlpha = true; // the HUD's translucent faces write their coverage, see LLDrawPoolAlpha::forwardRender()
        render_hud_attachments();
        gGLCoverageAlpha = false;
    }
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &after);
    if (after != target)
    {
        // A pass that went through an LLRenderTarget ends on the window's framebuffer; that
        // left the panel empty in v0.3.0. Keep at least the UI on the panel.
        LL_WARNS_ONCE("VR") << "HUD pass left framebuffer " << after << " bound instead of " << target << LL_ENDL;
        glBindFramebuffer(GL_FRAMEBUFFER, target);
        glDrawBuffer(GL_COLOR_ATTACHMENT0); // LLRenderTarget::flush() selected GL_BACK
        glReadBuffer(GL_COLOR_ATTACHMENT0);
    }

    LLGLSUIDefault gls_ui;
    gViewerWindow->setup2DRender();
    {
        // The opaque HUD shaders do not write coverage to alpha. Make every pixel they drew
        // opaque: those are the ones nearer than the cleared depth. The translucent faces
        // write no depth here, only their coverage; marked opaque, a HUD's soft shadow
        // turned solid black (v0.5.3).
        LLGLDepthTest depth(GL_TRUE, GL_FALSE, GL_GREATER);
        glDepthRange(1.0, 1.0);
        gGL.setColorMask(false, true);
        gUIProgram.bind();
        gl_rect_2d(0, height, width, 0, LLColor4::white);
        gGL.flush();
        gUIProgram.unbind();
        glDepthRange(0.0, 1.0);
        gGL.setColorMask(true, true);
    }

    // Not render_ui_2d(): with RenderUIBuffer on it draws through a render target and then
    // returns to the window's framebuffer, leaving the panel image empty.
    // Ordinary blending squares alpha on an empty target, which left translucent UI (pie
    // menus) nearly invisible; gGLCoverageAlpha accumulates it as coverage instead.
    gGLCoverageAlpha = true;
    gGL.blendFunc(LLRender::BF_SOURCE_ALPHA, LLRender::BF_ONE_MINUS_SOURCE_ALPHA);
    if (mChatOnly || !mPanelVisible)
    {
        gUIProgram.bind();
        drawChatOnly();
        gUIProgram.unbind();
        gViewerWindow->setup2DRender();
    }
    else
    {
        gViewerWindow->draw();
    }

    // The UI leaves a plain window-pixel coordinate system behind.
    gUIProgram.bind();
    // The mouse cursor is not part of the UI image; mark where the lasers land.
    for (S32 hand = 0; hand < 2; ++hand)
    {
        if (hand ? mLeftPanelHit : mPanelHit)
        {
            const S32 x = hand ? mLeftPointerX : mPointerX, y = hand ? mLeftPointerY : mPointerY;
            gl_rect_2d(x - 5, y + 5, x + 5, y - 5, LLColor4::black);
            gl_rect_2d(x - 3, y + 3, x + 3, y - 3, LLColor4::white);
        }
    }
    gGL.flush();
    gGLCoverageAlpha = false;
    gGL.blendFunc(LLRender::BF_SOURCE_ALPHA, LLRender::BF_ONE_MINUS_SOURCE_ALPHA);
    gUIProgram.unbind();
    gGL.setColorMask(true, false);

    const F32 height_m = mPanelWidth * height / width;
    if (shot && mBackend.readUI(shot->rgba, shot->width, shot->height))
    {
        std::copy(mPanelCentre, mPanelCentre + 3, shot->centre);
        std::copy(mPanelRot, mPanelRot + 4, shot->rot);
        shot->width_m = mPanelWidth;
        shot->height_m = height_m;
        shot->radius = panelRadius();
    }
    mBackend.endUI(mPanelCentre, mPanelRot, mPanelWidth, height_m, panelRadius());
}

// With only the chat shown: instead of the whole UI, only the conversation windows and the
// open menus are drawn (back to front, as the UI would), so nothing that overlaps them leaks
// onto the panel. Their rectangles also bound where the lasers hit the panel. With the
// panel hidden, a context menu is drawn alone the same way. In both, so are the windows
// of updatePopped().
void LLViewerVR::drawChatOnly()
{
    std::vector<LLView*> views;
    for (auto it = gFloaterView->getChildList()->rbegin(); it != gFloaterView->getChildList()->rend(); ++it)
    {
        LLFloater* floater = dynamic_cast<LLFloater*>(*it);
        if (floater && floater->isShown() && !floater->getHost() && ((mPanelVisible && isChatFloater(floater)) || isPopped(floater)))
        {
            views.push_back(floater);
        }
    }
    for (auto it = gMenuHolder->getChildList()->rbegin(); it != gMenuHolder->getChildList()->rend(); ++it)
    {
        if ((*it)->getVisible()) // context and pie menus
        {
            views.push_back(*it);
        }
    }
    if (LLUICtrl* top = gFocusMgr.getTopCtrl()) // an open drop-down list
    {
        views.push_back(top);
    }
    // A combo box draws its open list a second time on top, through the popup layer; drawn
    // only within its window, the controls below the box showed through the list (v0.6.21).
    static LLHandle<LLView> popup_holder;
    if (popup_holder.isDead())
    {
        if (LLPopupView* holder = gViewerWindow->getRootView()->findChild<LLPopupView>("popup_holder"))
        {
            popup_holder = holder->getHandle();
        }
    }
    if (LLPopupView* holder = static_cast<LLPopupView*>(popup_holder.get()))
    {
        for (const LLHandle<LLView>& handle : holder->getCurrentPopups())
        {
            LLView* popup = handle.get();
            if (popup && popup->getVisible() && std::find(views.begin(), views.end(), gFloaterView->getParentFloater(popup)) != views.end())
            {
                views.push_back(popup);
            }
        }
    }

    const LLVector2 scale = gViewerWindow->getDisplayScale();
    mPanelKeep.clear();
    LLView::sIsDrawing = true;
    LLView::sDirtyRect = gViewerWindow->getWindowRectScaled();
    gGL.matrixMode(LLRender::MM_MODELVIEW);
    gGL.loadIdentity();
    gGL.color4f(1.f, 1.f, 1.f, 1.f);
    gGL.pushMatrix();
    LLUI::pushMatrix();
    gGL.scaleUI(scale.mV[VX], scale.mV[VY], 1.f);
    for (LLView* view : views)
    {
        const LLRect r = view->calcScreenRect(); // UI units
        LLRect keep = view->calcScreenBoundingRect(); // a combo box's includes its open list
        if (dynamic_cast<PieMenu*>(view))
        {
            // A pie pops up at 1.7 times its radius, its shading ring 1.09 times that
            // (piemenu.cpp), and shrinks on the release of the press that opened it. In VR
            // that release goes to the tool, so it stays big; within its own rectangle only,
            // the outer half of the slices let the laser through.
            keep.stretch(ll_round(r.getWidth() / 2 * (1.7f * 1.09f - 1.f)));
        }
        mPanelKeep.emplace_back(llfloor(keep.mLeft * scale.mV[VX]), llceil(keep.mTop * scale.mV[VY]),
                                llceil(keep.mRight * scale.mV[VX]), llfloor(keep.mBottom * scale.mV[VY]));
        LLUI::pushMatrix();
        LLUI::translate((F32)r.mLeft, (F32)r.mBottom);
        // Alone on the panel a pie menu reads fainter than over the whole UI. Drawn over
        // itself, its 80% background covers 96%. Each time from the same origin: its draw()
        // moves the UI origin to its centre and leaves it there.
        for (S32 times = dynamic_cast<PieMenu*>(view) ? 2 : 1; times > 0; --times)
        {
            LLUI::pushMatrix();
            view->draw();
            LLUI::popMatrix();
        }
        LLUI::popMatrix();
    }
    LLUI::popMatrix();
    gGL.popMatrix();
    LLView::sIsDrawing = false;
}

// With the panel hidden or showing only the chat, a window the user asked for (an item of a
// pie or context menu, a link in the chat, the dialog of a chair just touched) would open
// out of sight. Those are drawn as well, until they close; windows and dialogs nobody asked
// for (a group's object calling) are not, but notices are (isNotice()). Back on the whole
// panel the list starts over.
void LLViewerVR::updatePopped()
{
    std::vector<LLFloater*> shown;
    for (LLView* view : *gFloaterView->getChildList())
    {
        LLFloater* floater = dynamic_cast<LLFloater*>(view);
        const LLNotificationsUI::LLToast* toast = dynamic_cast<LLNotificationsUI::LLToast*>(floater);
        if (floater && floater->isShown() && !floater->getHost() && (!toast || isNotice(toast))) // not chat bubbles
        {
            shown.push_back(floater);
        }
    }
    // A new conversation opens as a tab of a window that may be open already: the keyboard
    // focus moving into a window counts as that window opening.
    LLView* focus = dynamic_cast<LLView*>(gFocusMgr.getKeyboardFocus());
    LLFloater* focus_floater = focus && focus != mFocusBefore ? gFloaterView->getParentFloater(focus) : nullptr;
    const bool asked = mPressTimer.getStarted() && mPressTimer.getElapsedTimeF32() < POP_AFTER_PRESS;

    if (mPanelVisible && !mChatOnly)
    {
        mPopped.clear();
        // A window asked for that comes up over the conversation window goes beside it, as the
        // settings do (Sinan: on the whole panel a profile opened from it covered it).
        LLFloater* chat = chatFloater();
        for (LLFloater* floater : shown)
        {
            const bool opened = std::find(mShownBefore.begin(), mShownBefore.end(), floater) == mShownBefore.end();
            LLScriptFloater* dialog = dynamic_cast<LLScriptFloater*>(floater);
            if (chat && floater != chat && asked && opened && !dynamic_cast<LLNotificationsUI::LLToast*>(floater)
                && (!dialog || fromTouched(dialog)) && floater->calcScreenRect().overlaps(chat->calcScreenRect()))
            {
                putBeside(chat, { floater });
            }
        }
        giveRoomBack(nullptr);
    }
    else
    {
        mPopped.erase(std::remove_if(mPopped.begin(), mPopped.end(),
                                     [](const LLHandle<LLFloater>& h) { return h.isDead() || !h.get()->isShown() || h.get()->getHost(); }),
                      mPopped.end());
        for (LLFloater* floater : shown)
        {
            const bool opened = floater == focus_floater || std::find(mShownBefore.begin(), mShownBefore.end(), floater) == mShownBefore.end();
            const bool notice = dynamic_cast<LLNotificationsUI::LLToast*>(floater) != nullptr; // see isNotice(), asked for or not
            LLScriptFloater* dialog = dynamic_cast<LLScriptFloater*>(floater);
            if ((notice || (asked && (!dialog || fromTouched(dialog)))) && opened && !isPopped(floater) && !(mChatOnly && isChatFloater(floater)))
            {
                popUp(floater);
            }
        }
        arrangePopped();
    }
    mShownBefore.assign(shown.begin(), shown.end());
    mFocusBefore = focus;
}

// Shows a window with the chat alone or on a hidden panel (see updatePopped()).
void LLViewerVR::popUp(LLFloater* floater)
{
    // On a hidden panel, beside the window shown already, not over it (Sinan: a profile opened
    // from a conversation covered it). With the chat, arrangePopped().
    LLFloater* before = mChatOnly || dynamic_cast<LLNotificationsUI::LLToast*>(floater) ? nullptr : poppedAnchor();
    if (before && !dynamic_cast<const LLNotificationsUI::LLToast*>(before) && floater->calcScreenRect().overlaps(before->calcScreenRect()))
    {
        const LLRect b = before->calcScreenRect(), view = gFloaterView->calcScreenRect();
        const S32 width = floater->getRect().getWidth(), GAP = 4;
        const S32 left = b.mRight + GAP + width <= view.mRight ? b.mRight + GAP : b.mLeft - GAP - width;
        S32 x = 0, y = 0;
        gFloaterView->screenPointToLocal(left, b.mTop - floater->getRect().getHeight(), &x, &y);
        const LLCoordGL place = placeOf(floater);
        floater->setOrigin(x, y);
        gFloaterView->adjustToFitScreen(floater, false);
        if (isChatFloater(floater))
        {
            madeRoom(floater, place, false, { before });
        }
    }
    mPopped.push_back(floater->getHandle());
    // Where the user looks, not at the window's corner of the panel. With the chat, and a notice
    // on a hidden panel, round the window already in front: see arrangePopped() (the
    // screenshot's notice threw a conversation aside).
    if (!mChatOnly && poppedAnchor() == floater)
    {
        placePanel(floater);
    }
}

// The window a hidden panel is placed around and follows with: the newest shown on it that
// is not a notice, or else the oldest notice. Notices go round it (arrangePopped()).
LLFloater* LLViewerVR::poppedAnchor() const
{
    LLFloater* notice = nullptr;
    for (auto it = mPopped.rbegin(); it != mPopped.rend(); ++it)
    {
        LLFloater* floater = it->get();
        if (floater && !dynamic_cast<LLNotificationsUI::LLToast*>(floater))
        {
            return floater;
        }
        notice = floater ? floater : notice;
    }
    return notice;
}

// The windows shown with the chat alone, or on a hidden panel, go round the window the panel
// is placed around (the conversation window; on a hidden panel poppedAnchor()), so they move
// with it and do not cover it or push it aside: script dialogs (with the chat) right above
// it, notices above those (the newest on top), anything else (the settings) to its right.
// Above it when the two fit in the image's height, else beside it, up from its bottom. None
// of them is cut off at the image's edge (Sinan): where they do not fit, the anchor moves
// over on the panel and the panel the other way, so it stays where it is seen (moveShown()),
// and back as they close: it stayed there, and with every notice and window the conversation
// went further into the panel's bottom left corner (Sinan).
// Each frame: notices are moved by their channel too.
// shortcut: a column taller than the image is still cut at its top; trim it if that happens.
void LLViewerVR::arrangePopped()
{
    LLFloater* anchor = mChatOnly ? chatFloater() : mPanelVisible ? nullptr : poppedAnchor();
    giveRoomBack(anchor);
    if (!anchor)
    {
        return;
    }
    const S32 GAP = 4;
    std::vector<LLFloater*> column, others; // bottom up; left to right
    for (S32 pass = 0; pass < 2; ++pass) // the dialogs first, nearest the anchor
    {
        for (const LLHandle<LLFloater>& handle : mPopped)
        {
            LLFloater* floater = handle.get();
            if (!floater || floater == anchor) // a conversation popped on a hidden panel stays put
            {
                continue;
            }
            const bool dialog = mChatOnly && dynamic_cast<LLScriptFloater*>(floater) != nullptr;
            const bool notice = dynamic_cast<LLNotificationsUI::LLToast*>(floater) != nullptr;
            if (pass == 0 ? dialog : notice)
            {
                column.push_back(floater);
            }
            else if (pass == 1 && mChatOnly && !dialog && !notice)
            {
                others.push_back(floater);
            }
        }
    }
    S32 column_height = 0, column_width = 0, others_width = 0, others_height = 0;
    for (const LLFloater* floater : column)
    {
        column_height += GAP + floater->getRect().getHeight();
        column_width = llmax(column_width, GAP + floater->getRect().getWidth());
    }
    for (const LLFloater* floater : others)
    {
        others_width += GAP + floater->getRect().getWidth();
        others_height = llmax(others_height, floater->getRect().getHeight());
    }
    const LLRect view = gFloaterView->calcScreenRect(); // UI units
    LLRect c = anchor->calcScreenRect();
    // How far the chat moves is worked out from its own place. A window shown on a hidden
    // panel, which may stand beside another, goes back once it closes.
    const LLCoordGL place = placeOf(anchor);
    const S32 back_x = mChatOnly ? place.mX - anchor->getRect().mLeft : 0;
    const S32 back_y = mChatOnly ? place.mY - anchor->getRect().mBottom : 0;
    c.translate(back_x, back_y);
    const bool beside = c.getHeight() + column_height > view.getHeight();
    // The column's bottom: right above the anchor, or beside it from its bottom, but low
    // enough to end in the image.
    auto column_bottom = [&]() { return beside ? llmax(view.mBottom, llmin(c.mBottom, view.mTop - column_height + GAP)) : c.mTop + GAP; };
    LLRect group = c;
    group.mTop = llmax(group.mTop, column_bottom() + column_height - GAP);
    const S32 column_right = (beside ? c.mRight : c.mLeft) + column_width;
    const S32 others_right = (beside ? c.mRight + column_width : c.mRight) + others_width;
    group.mRight = llmax(c.mRight, llmax(column_right, others_right));
    group.mTop = llmax(group.mTop, c.mBottom + others_height);
    S32 sx = 0, sy = 0;
    if (group.mRight > view.mRight)
    {
        sx = view.mRight - group.mRight;
    }
    if (group.mLeft + sx < view.mLeft)
    {
        sx = view.mLeft - group.mLeft;
    }
    if (group.mTop > view.mTop)
    {
        sy = view.mTop - group.mTop;
    }
    if (group.mBottom + sy < view.mBottom)
    {
        sy = view.mBottom - group.mBottom;
    }
    if (back_x + sx || back_y + sy)
    {
        moveShown(anchor, back_x + sx, back_y + sy);
    }
    c.translate(sx, sy);
    if (mChatOnly || sx || sy)
    {
        madeRoom(anchor, place, true, others);
    }
    auto put = [](LLFloater* floater, S32 left, S32 bottom)
    {
        S32 x = 0, y = 0;
        gFloaterView->screenPointToLocal(left, bottom, &x, &y);
        if (floater->getRect().mLeft != x || floater->getRect().mBottom != y)
        {
            floater->setOrigin(x, y);
        }
    };
    S32 y = column_bottom();
    for (LLFloater* floater : column)
    {
        put(floater, beside ? c.mRight + GAP : c.mLeft, y);
        y += GAP + floater->getRect().getHeight();
    }
    S32 x = (beside ? c.mRight + column_width : c.mRight) + GAP;
    for (LLFloater* floater : others)
    {
        put(floater, x, c.mBottom);
        x += GAP + floater->getRect().getWidth();
    }
}

// Where a window stood on the panel before it made room for others: where it is, if it did
// not, or if it was moved since (by the user, or with the viewer's window changing size).
LLCoordGL LLViewerVR::placeOf(const LLFloater* window) const
{
    const LLCoordGL now(window->getRect().mLeft, window->getRect().mBottom);
    for (const MadeRoom& moved : mMadeRoom)
    {
        if (moved.window.get() == window && moved.to == now)
        {
            return moved.from;
        }
    }
    return now;
}

// Keeps in mind that `window` made room where it now is; `from`: its placeOf() before that.
void LLViewerVR::madeRoom(LLFloater* window, const LLCoordGL& from, bool alone, const std::vector<LLFloater*>& others)
{
    const LLCoordGL now(window->getRect().mLeft, window->getRect().mBottom);
    mMadeRoom.erase(std::remove_if(mMadeRoom.begin(), mMadeRoom.end(), [&](const MadeRoom& moved) { return moved.window.get() == window; }),
                    mMadeRoom.end());
    if (!(now == from))
    {
        MadeRoom moved{ window->getHandle(), from, now, alone, {} };
        for (LLFloater* other : others)
        {
            moved.others.push_back(other->getHandle());
        }
        mMadeRoom.push_back(moved);
    }
}

// Puts the windows that made room back in their places, all but `anchor` (arrangePopped()
// sees to it), those still shown on a hidden panel, and on the whole panel those that the
// windows they made room for still stand beside. Where the panel turned along as it made room
// (moveShown()), it turns back with it on the whole panel, so the conversation window stays
// where it is seen; also once the panel went from the chat alone to the whole of it.
void LLViewerVR::giveRoomBack(const LLFloater* anchor)
{
    const bool whole = mPanelVisible && !mChatOnly;
    const std::vector<MadeRoom> all = std::move(mMadeRoom);
    mMadeRoom.clear();
    for (MadeRoom moved : all)
    {
        LLFloater* window = moved.window.get();
        if (!window || !(LLCoordGL(window->getRect().mLeft, window->getRect().mBottom) == moved.to))
        {
            continue; // closed for good, or moved since
        }
        const S32 x = moved.from.mX - moved.to.mX, y = moved.from.mY - moved.to.mY;
        const bool beside = std::any_of(moved.others.begin(), moved.others.end(),
                                        [](const LLHandle<LLFloater>& h) { return !h.isDead() && h.get()->isShown(); });
        if (window == anchor || (whole ? beside : !mPanelVisible && isPopped(window)))
        {
            mMadeRoom.push_back(moved);
            continue;
        }
        if (window->isPositioning(LLFloaterEnums::POSITIONING_SPECIFIED))
        {
            window->setOpenPositioning(LLFloaterEnums::POSITIONING_RELATIVE); // see putBeside()
        }
        if (whole && moved.alone && window->isShown())
        {
            moveShown(window, x, y);
        }
        else
        {
            window->translate(x, y);
        }
    }
}

// Moves a window shown alone on the panel (chat only, hidden) by `x`, `y` UI units, and the
// panel the other way round the eyes, so the window stays where it is seen.
void LLViewerVR::moveShown(LLFloater* floater, S32 x, S32 y)
{
    const F32 radius = panelRadius();
    F32 dx = 0.f, dy = 0.f;
    windowOffset(floater, dx, dy);
    float seen[3], eyes[3], look[3];
    panelPoint(mPanelCentre, mPanelRot, radius, dx, dy, seen);
    for (S32 i = 0; i < 3; ++i)
    {
        eyes[i] = (mEyes[0].pos[i] + mEyes[1].pos[i]) / 2.f;
        look[i] = seen[i] - eyes[i];
    }
    const F32 distance = sqrtf(look[0] * look[0] + look[1] * look[1] + look[2] * look[2]);
    floater->translate(x, y);
    if (distance < 0.01f)
    {
        return;
    }
    for (float& part : look)
    {
        part /= distance;
    }
    windowOffset(floater, dx, dy);
    placeAlong(eyes, look, distance, dx, dy, mPanelCentre, mPanelRot, radius);
}

// From a hidden panel to the whole of it with no conversation window on it, which comes with its
// middle where the eyes look: the windows shown on the hidden panel go to its middle, so they stay where they were seen
// (Sinan: a chair's dialog went to the panel's top right corner, a conversation aside).
void LLViewerVR::centrePopped()
{
    const LLFloater* anchor = poppedAnchor();
    if (!anchor)
    {
        return;
    }
    const LLRect middle = gViewerWindow->getWindowRectScaled(), a = anchor->calcScreenRect();
    const S32 x = middle.getCenterX() - a.getCenterX(), y = middle.getCenterY() - a.getCenterY();
    for (const LLHandle<LLFloater>& handle : mPopped)
    {
        LLFloater* floater = handle.get();
        if (floater && !dynamic_cast<LLNotificationsUI::LLToast*>(floater)) // notices go back to their channel
        {
            floater->translate(x, y);
            gFloaterView->adjustToFitScreen(floater, false);
        }
    }
}

// Stands windows beside the conversation window on the whole panel, not over it. With no room
// on its right, the conversation window moves left while they are open (Sinan: the settings
// were cut off at the panel's edge), and the panel the other way, so that it stays where it
// is seen, as with the chat alone (Sinan: it went off to the left); what still does not fit
// goes over it.
void LLViewerVR::putBeside(LLFloater* chat, const std::vector<LLFloater*>& windows)
{
    const S32 GAP = 4;
    const LLRect view = gFloaterView->calcScreenRect();
    LLRect c = chat->calcScreenRect();
    S32 over = c.mRight - view.mRight;
    for (const LLFloater* window : windows)
    {
        over += GAP + window->getRect().getWidth();
    }
    if (over > 0 && !windows.empty())
    {
        const S32 left = -llmin(over, llmax(c.mLeft - view.mLeft, 0));
        const LLCoordGL place = placeOf(chat);
        moveShown(chat, left, 0);
        madeRoom(chat, place, true, windows); // until they close
        chat->setOpenPositioning(LLFloaterEnums::POSITIONING_SPECIFIED); // as the windows below
        c.translate(left, 0);
    }
    for (LLFloater* window : windows)
    {
        S32 x = 0, y = 0;
        gFloaterView->screenPointToLocal(c.mRight + GAP, c.mBottom, &x, &y);
        window->setOrigin(x, y);
        gFloaterView->adjustToFitScreen(window, false);
        // Left as it was, Firestorm put it back where it was saved, over the conversation, a
        // second later (Sinan): LLFloaterView::reshape() does so with every window that keeps
        // its relative place. Its saved place stays; it opens there again (applyRectControl()).
        window->setOpenPositioning(LLFloaterEnums::POSITIONING_SPECIFIED);
        c.mRight += GAP + window->getRect().getWidth();
    }
}

// Once a VR session, as the panel first comes up with it, the conversation window goes to the
// panel's middle: it came up where it was last left, which may be its side, the panel then all
// to one side of the eyes (Sinan). Moved since, it stays where it is put. As VR stops it goes
// back to where it stood on the desktop, unless moved by the user meanwhile.
void LLViewerVR::centreChat()
{
    LLFloater* chat = chatFloater();
    if (mChatCentred || !chat)
    {
        return;
    }
    mChatCentred = true;
    const LLRect view = gFloaterView->calcScreenRect(), c = chat->calcScreenRect();
    mChatDesktop = placeOf(chat);
    chat->translate(view.getCenterX() - c.getCenterX(), view.getCenterY() - c.getCenterY());
    mChatMiddle = LLCoordGL(chat->getRect().mLeft, chat->getRect().mBottom);
    mChatCentredWindow = chat->getHandle();
}

// The whole panel, up from hidden. It comes with the conversation window where the eyes look,
// wherever that stands on it (Sinan: put in the middle by hand, it was seen a little aside),
// and the windows shown on the hidden panel beside it (a profile covered it).
void LLViewerVR::bringUpPanel()
{
    resetPanelSize();
    centreChat();
    LLFloater* chat = chatFloater();
    if (!chat)
    {
        centrePopped();
        placePanel(nullptr);
        return;
    }
    const LLCoordGL place = placeOf(chat);
    chat->setOrigin(place.mX, place.mY);
    placePanel(chat);
    std::vector<LLFloater*> others;
    for (const LLHandle<LLFloater>& handle : mPopped)
    {
        LLFloater* floater = handle.get();
        if (floater && floater != chat && !dynamic_cast<LLNotificationsUI::LLToast*>(floater)) // notices go back to their channel
        {
            others.push_back(floater);
        }
    }
    putBeside(chat, others);
}

bool LLViewerVR::isPopped(const LLFloater* floater) const
{
    return std::any_of(mPopped.begin(), mPopped.end(), [&](const LLHandle<LLFloater>& h) { return h.get() == floater; });
}

// Draws the on-screen keyboard into its own quad layer, in front of the panel.
void LLViewerVR::drawKeyboard(ShotLayer* shot)
{
    const S32 width = LLVRKeyboard::WIDTH, height = LLVRKeyboard::height();
    if (!mBackend.beginUI(LLVRBackend::UI_KEYBOARD, width, height))
    {
        return;
    }
    GLint viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);
    glViewport(0, 0, width, height);
    gGL.setColorMask(true, true);
    glClearColor(0.f, 0.f, 0.f, 0.f);
    glClear(GL_COLOR_BUFFER_BIT);
    {
        LLGLSUIDefault gls_ui;
        gl_state_for_2d(width, height);
        gGLCoverageAlpha = true;
        gGL.blendFunc(LLRender::BF_SOURCE_ALPHA, LLRender::BF_ONE_MINUS_SOURCE_ALPHA);
        gUIProgram.bind();
        mKeyboard.draw(mKeyboardHit, laserColour());
        for (S32 hand = 0; hand < 2; ++hand)
        {
            if (mKeyboardHit[hand].part != LLVRKeyboard::NONE && mDragHand != hand)
            {
                const S32 x = mKeyboardX[hand], y = mKeyboardY[hand];
                gl_rect_2d(x - 6, y + 6, x + 6, y - 6, LLColor4::black);
                gl_rect_2d(x - 4, y + 4, x + 4, y - 4, LLColor4::white);
            }
        }
        gGL.flush();
        gUIProgram.unbind();
        gGLCoverageAlpha = false;
        gGL.blendFunc(LLRender::BF_SOURCE_ALPHA, LLRender::BF_ONE_MINUS_SOURCE_ALPHA);
    }
    gGL.setColorMask(true, false);
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    const F32 height_m = mKeyboardWidth * height / width;
    if (shot && mBackend.readUI(shot->rgba, shot->width, shot->height))
    {
        std::copy(mKeyboardCentre, mKeyboardCentre + 3, shot->centre);
        std::copy(mKeyboardRot, mKeyboardRot + 4, shot->rot);
        shot->width_m = mKeyboardWidth;
        shot->height_m = height_m;
    }
    mBackend.endUI(mKeyboardCentre, mKeyboardRot, mKeyboardWidth, height_m);
}

// A dot low in the field of view while messages came in with the panel hidden; drawn into
// the eye just rendered, fixed to the head so it is seen wherever one looks.
void LLViewerVR::drawMessageDot(F32 aside, const LLColor4& colour)
{
    float head[3], offset[3], right[3], up[3];
    const float AHEAD[3] = { aside, -0.3f, -1.f }, RIGHT[3] = { 1.f, 0.f, 0.f }, UP[3] = { 0.f, 1.f, 0.f };
    rotate(mEyes[0].rot, AHEAD, offset);
    rotate(mEyes[0].rot, RIGHT, right);
    rotate(mEyes[0].rot, UP, up);
    for (S32 i = 0; i < 3; ++i)
    {
        head[i] = (mEyes[0].pos[i] + mEyes[1].pos[i]) / 2.f + offset[i];
    }
    const LLVector3 centre = mBaseOrigin + toAgent(trackingToLocal(head));
    const LLVector3 x_axis = toAgent(trackingToLocal(right)) * MESSAGE_DOT_RADIUS;
    const LLVector3 y_axis = toAgent(trackingToLocal(up)) * MESSAGE_DOT_RADIUS;
    const F32 glow = 0.7f + 0.3f * sinf((F32)LLFrameTimer::getElapsedSeconds() * 4.f);

    gViewerWindow->setup3DRender();
    LLGLSUIDefault gls_ui;
    gUIProgram.bind();
    gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    gGL.begin(LLRender::TRIANGLES);
    gGL.color4f(colour.mV[VRED], colour.mV[VGREEN], colour.mV[VBLUE], glow);
    const S32 STEPS = 24;
    for (S32 i = 0; i < STEPS; ++i)
    {
        const F32 a0 = F_TWO_PI * i / STEPS, a1 = F_TWO_PI * (i + 1) / STEPS;
        gGL.vertex3fv(centre.mV);
        gGL.vertex3fv((centre + x_axis * cosf(a0) + y_axis * sinf(a0)).mV);
        gGL.vertex3fv((centre + x_axis * cosf(a1) + y_axis * sinf(a1)).mV);
    }
    gGL.end();
    gGL.flush();
    gUIProgram.unbind();
}

void LLViewerVR::noteChat(const LLChat& chat)
{
    static LLCachedControl<bool> private_only(gSavedSettings, "CosyVRMessageDotPrivateOnly", true);
    if (chat.mSourceType == CHAT_SOURCE_AGENT && !private_only)
    {
        noteMessage(chat.mFromID);
    }
}

void LLViewerVR::noteMessage(const LLUUID& from)
{
    if (mBackend.isInitialized() && !chatInSight() && from.notNull() && from != gAgentID)
    {
        mUnread = true;
    }
}

// The panel is shown (whole, or the chat alone), or a conversation window is shown on the
// hidden one (from the pie menu, say): its messages are seen as they come, no dot for them.
bool LLViewerVR::chatInSight() const
{
    return mPanelVisible || std::any_of(mPopped.begin(), mPopped.end(), [](const LLHandle<LLFloater>& h)
    {
        LLFloater* floater = h.get();
        return floater && floater->isShown() && isChatFloater(floater);
    });
}

// Entering "chat only": the conversations window, with the IMs, comes up if it is not shown.
// Any conversation window open used to do, and a nearby chat torn off to a corner kept the
// IMs away (Sinan).
void LLViewerVR::showChat()
{
    const LLFloater* conversations = LLFloaterReg::findInstance("fs_im_container");
    if (!conversations || !conversations->isShown())
    {
        LLFloaterReg::showInstance("fs_im_container");
    }
}

// Puts the panel square on to the line of sight, at its distance from the eyes, with the
// middle of `around` (a window; the whole panel when null) where the eyes look: text reads
// best seen straight on.
void LLViewerVR::placePanel(const LLView* around)
{
    const LLRect window = gViewerWindow->getWindowRectRaw();
    if (window.getWidth() <= 0 || window.getHeight() <= 0)
    {
        return;
    }
    F32 dx = 0.f, dy = 0.f;
    windowOffset(around, dx, dy);
    float eyes[3];
    for (S32 i = 0; i < 3; ++i)
    {
        eyes[i] = (mEyes[0].pos[i] + mEyes[1].pos[i]) / 2.f;
    }
    placeAhead(eyes, mEyes[0].rot, mPanelDistance, dx, dy, mPanelCentre, mPanelRot, panelRadius());
    mLift = mLiftTo = 0.f; // see liftPanel()
    // Which window a jump of the panel was for (the chat seen thrown aside by a notice).
    LL_INFOS("VR") << "Panel placed around " << (around ? around->getName() : std::string("its middle")) << (mChatOnly ? ", chat only" : "")
                   << (mPanelVisible ? "" : ", hidden") << LL_ENDL;
}

// The whole panel comes up at its default width and distance each time it is brought up
// (Sinan: nearly all of it in view, the edges a slight turn of the head away; nearer, the
// eyes on its top menus turned it away). Moving and resizing it holds until it is hidden.
void LLViewerVR::resetPanelSize()
{
    mPanelWidth = llclamp((F32)gSavedSettings.getControl("CosyVRPanelWidth")->getDefault().asReal(), PANEL_NARROW, PANEL_WIDE);
    mPanelDistance = llclamp((F32)gSavedSettings.getControl("CosyVRPanelDistance")->getDefault().asReal(), PANEL_NEAR, PANEL_FAR);
}

// Metres from the panel's middle to a window's (in the panel's plane, right and up); none
// for no window.
void LLViewerVR::windowOffset(const LLView* around, F32& dx, F32& dy) const
{
    const LLRect window = gViewerWindow->getWindowRectRaw();
    dx = dy = 0.f;
    if (around && window.getWidth() > 0 && window.getHeight() > 0)
    {
        const LLVector2 scale = gViewerWindow->getDisplayScale();
        const LLRect r = around->calcScreenRect(); // UI units
        dx = (r.getCenterX() * scale.mV[VX] / window.getWidth() - 0.5f) * mPanelWidth;
        dy = (r.getCenterY() * scale.mV[VY] / window.getHeight() - 0.5f) * mPanelWidth * window.getHeight() / window.getWidth();
    }
}

// The trigger pressed on the title bar of a window shown on its own (chat only, or a popped
// window): instead of moving the window across the panel, where it went out of the image's
// bottom and seemed to shrink, the panel goes round the eyes with the laser, the window
// staying square on to them at its distance. See updatePointer(). Not with other windows
// shown on a hidden panel: they all went along as one (Sinan: a profile and the conversation
// it was opened from), so the window moves across the panel, as on the whole panel.
bool LLViewerVR::startTitleDrag(LLView* title)
{
    const LLView* window = title ? title->getParent() : nullptr;
    if (!window || !mSteady.valid)
    {
        return false;
    }
    if (!mChatOnly && std::any_of(mPopped.begin(), mPopped.end(), [&](const LLHandle<LLFloater>& h)
    {
        const LLFloater* floater = h.get();
        return floater && floater != window && floater->isShown() && !dynamic_cast<const LLNotificationsUI::LLToast*>(floater);
    }))
    {
        return false;
    }
    windowOffset(window, mTitleDragX, mTitleDragY);
    float middle[3], point[3];
    panelPoint(mPanelCentre, mPanelRot, panelRadius(), mTitleDragX, mTitleDragY, middle);
    for (S32 i = 0; i < 3; ++i)
    {
        const F32 eyes = (mEyes[0].pos[i] + mEyes[1].pos[i]) / 2.f;
        middle[i] -= eyes;
        point[i] = mSteady.pos[i] + mSteady.dir[i] * mLaserLength - eyes;
    }
    mTitleDragHeading = headingChange(headingOf(point), headingOf(middle));
    mTitleDragPitch = pitchOf(middle) - pitchOf(point);
    mTitleDragDistance = llclamp(sqrtf(middle[0] * middle[0] + middle[1] * middle[1] + middle[2] * middle[2]), PANEL_NEAR, PANEL_FAR);
    mTitleDragAlong = mLaserLength;
    mTitleDrag = true;
    return true;
}

// Where the line of sight meets the panel, window pixels (origin bottom left), whatever of
// it is shown.
bool LLViewerVR::gazePoint(S32& x, S32& y) const
{
    const LLRect window = gViewerWindow->getWindowRectRaw();
    if (window.getWidth() <= 0 || window.getHeight() <= 0)
    {
        return false;
    }
    const float FORWARD[3] = { 0.f, 0.f, -1.f };
    float eyes[3], look[3];
    rotate(mEyes[0].rot, FORWARD, look);
    for (S32 i = 0; i < 3; ++i)
    {
        eyes[i] = (mEyes[0].pos[i] + mEyes[1].pos[i]) / 2.f;
    }
    F32 along = 0.f;
    const F32 height = mPanelWidth * window.getHeight() / window.getWidth(), radius = panelRadius();
    return radius > 0.f ? hitCylinder(mPanelCentre, mPanelRot, mPanelWidth, height, radius, window.getWidth(), window.getHeight(), eyes, look, x, y, along)
                        : hitQuad(mPanelCentre, mPanelRot, mPanelWidth, height, window.getWidth(), window.getHeight(), eyes, look, x, y, along);
}

void LLViewerVR::onIdle(void* self)
{
    LLViewerVR* vr = static_cast<LLViewerVR*>(self);
    if (vr->mShotWanted)
    {
        vr->takeScreenshot(); // first, while the eyes, camera and layers are still the last frame's
    }
    vr->applyGraphics(vr->mBackend.isInitialized());
    vr->applyInput();
    if (vr->mShotSaving.valid() && vr->mShotSaving.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        const std::pair<bool, std::string> saved = vr->mShotSaving.get();
        LLStringUtil::format_map_t args;
        args["[PATH]"] = saved.second;
        std::string message = LLVRLanguage::text(saved.first ? "screenshot_saved" : "screenshot_failed");
        LLStringUtil::format(message, args);
        LLNotificationsUtil::add("SystemMessageTip", LLSD().with("MESSAGE", message));
    }
}

// Renders the right eye again as the last frame placed it, at the size of the eye's own image
// in the headset: frames are drawn at the window's size, which left the picture about half the
// headset's resolution upwards. display() draws it as one eye of its own (see beginEye() and
// endEye()); the headset misses a frame or two meanwhile.
void LLViewerVR::takeScreenshot()
{
    mShotWanted = false;
    const LLVREye& eye = mEyes[1];
    const F32 tan_width = eye.tan_fov[1] - eye.tan_fov[0], tan_height = eye.tan_fov[2] - eye.tan_fov[3];
    const S32 width = mBackend.eyeImageWidth(1) & ~3; // rows of whole 4 byte words for glReadPixels
    const S32 height = tan_width > 0.f ? ll_round(width * tan_height / tan_width) : 0;
    if (width <= 0 || height <= 0)
    {
        return;
    }
    LLPointer<LLImageRaw> image = new LLImageRaw(width, height, 3);
    LLViewerCamera& camera = LLViewerCamera::instance();
    const LLVector3 origin = camera.getOrigin(), at = camera.getAtAxis(), left = camera.getLeftAxis(), up = camera.getUpAxis();
    mShotRendering = true;
    gViewerWindow->simpleSnapshot(image, width, height, 1, true);
    mShotRendering = false;
    mEye = -1;
    camera.setOrigin(origin);
    camera.setAxes(at, left, up);
    gViewerWindow->setup3DRender();
    saveScreenshot(image, std::move(mShotPanel), std::move(mShotKeyboard), std::move(mShotWrist));
}

void LLViewerVR::requestScreenshot(bool by_wrist)
{
    // One at a time: a new std::async future would wait for the old one where it is assigned.
    if (mBackend.isInitialized() && !mShotSaving.valid())
    {
        mShotPending = true;
        mShotByWrist = by_wrist;
    }
}

namespace
{
    // Pictures\CosyVR: outside the viewer's folder, so screenshots survive reinstalling it.
    std::string screenshotFolder()
    {
        std::string folder;
        PWSTR pictures = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &pictures)))
        {
            folder = ll_convert_wide_to_string(std::wstring(pictures)) + "\\CosyVR";
        }
        CoTaskMemFree(pictures);
        if (folder.empty())
        {
            folder = gDirUtilp->getOSUserDir() + "\\CosyVR";
        }
        LLFile::mkdir(folder);
        return folder;
    }

    // An image's premultiplied RGBA pixel laid over an RGB one.
    void over(U8* dst, const U8* src)
    {
        const U32 keep = 255 - src[3];
        for (S32 c = 0; c < 3; ++c)
        {
            dst[c] = (U8)llmin(255U, src[c] + (dst[c] * keep + 127) / 255);
        }
    }
}

// Worker thread: lays the panel, the keyboard and the wrist menu over the eye's image, as the
// headset's compositor does, and saves the result. The image is the right eye's own (see
// takeScreenshot()), so each of its pixels is a ray through that eye's field of view.
void LLViewerVR::saveScreenshot(LLImageRaw* image, ShotLayer panel, ShotLayer keyboard, ShotLayer wrist)
{
    const LLVREye eye = mEyes[1];
    char stamp[32];
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &now);
    std::strftime(stamp, sizeof(stamp), "CosyVR_%Y-%m-%d_%H-%M-%S.png", &local);
    const std::string path = screenshotFolder() + "\\" + stamp;
    make_ui_sound("UISndSnapshot");

    mShotSaving = std::async(std::launch::async, [eye, path, raw = LLPointer<LLImageRaw>(image), panel = std::move(panel), keyboard = std::move(keyboard),
                                                        wrist = std::move(wrist)]() mutable // writes into raw
    {
        const F32 tan_width = eye.tan_fov[1] - eye.tan_fov[0], tan_height = eye.tan_fov[2] - eye.tan_fov[3];
        const S32 width = raw->getWidth(), height = raw->getHeight();
        U8* out = raw->getData();
        auto hit = [&](const ShotLayer& layer, F32 u, F32 v, S32& px, S32& py)
        {
            // The ray through this point of the image, in tracking space.
            const float local[3] = { eye.tan_fov[0] + u * tan_width, eye.tan_fov[3] + v * tan_height, -1.f };
            float dir[3];
            rotate(eye.rot, local, dir);
            F32 along = 0.f;
            return layer.radius > 0.f
                ? hitCylinder(layer.centre, layer.rot, layer.width_m, layer.height_m, layer.radius, layer.width, layer.height, eye.pos, dir, px, py, along)
                : hitQuad(layer.centre, layer.rot, layer.width_m, layer.height_m, layer.width, layer.height, eye.pos, dir, px, py, along);
        };
        // A pixel on a layer averages SAMPLES x SAMPLES rays: a picture pixel spans about two of the
        // panel's, and one ray each left its text broken.
        constexpr S32 SAMPLES = 3;
        for (S32 y = 0; y < height; ++y)
        {
            for (S32 x = 0; x < width; ++x)
            {
                U8* pixel = out + ((size_t)y * width + x) * 3;
                for (const ShotLayer* layer : { &panel, &keyboard, &wrist })
                {
                    S32 px = 0, py = 0;
                    if (layer->rgba.empty() || !hit(*layer, (x + 0.5f) / width, (y + 0.5f) / height, px, py))
                    {
                        continue;
                    }
                    U32 sum[4] = {};
                    for (S32 sy = 0; sy < SAMPLES; ++sy)
                    {
                        for (S32 sx = 0; sx < SAMPLES; ++sx)
                        {
                            if (hit(*layer, (x + (sx + 0.5f) / SAMPLES) / width, (y + (sy + 0.5f) / SAMPLES) / height, px, py))
                            {
                                const U8* texel = &layer->rgba[((size_t)py * layer->width + px) * 4];
                                for (S32 c = 0; c < 4; ++c)
                                {
                                    sum[c] += texel[c];
                                }
                            }
                        }
                    }
                    U8 average[4];
                    for (S32 c = 0; c < 4; ++c)
                    {
                        average[c] = (U8)((sum[c] + SAMPLES * SAMPLES / 2) / (SAMPLES * SAMPLES));
                    }
                    over(pixel, average);
                }
            }
        }
        LLPointer<LLImagePNG> png = new LLImagePNG;
        bool saved = png->encode(raw, 0.f);
        if (saved)
        {
            llofstream file(path.c_str(), std::ios::binary);
            file.write((const char*)png->getData(), png->getDataSize());
            saved = file.good();
        }
        LL_INFOS("VR") << "Screenshot " << width << "x" << height << (saved ? " saved to " : " could not be saved to ") << path << LL_ENDL;
        return std::make_pair(saved, path);
    });
}

// Shows the on-screen keyboard while a text field has the keyboard focus. It comes up below
// the window being typed in each time, goes to another window as a field of that is pressed,
// and comes along with the panel following the head. Moved by hand it stays there until it
// closes or the panel follows; the size, distance and height it was
// given are kept, not the side: it came up over the window, or off to its side (Sinan).
void LLViewerVR::updateKeyboard()
{
    // Only once a text field was pressed (mKeyboardWanted): a press anywhere on a conversation
    // window gives its text field the focus, and the keyboard came up with every one.
    LLUICtrl* focus = dynamic_cast<LLUICtrl*>(gFocusMgr.getKeyboardFocus());
    LLUICtrl* field = mKeyboardField.get();
    if (mKeyboardShown && mKeyboardWanted && panelShown() && dynamic_cast<FSChatHistory*>(focus) && field && field->isInVisibleChain())
    {
        // Text of a conversation's history is selected, mostly to paste it into the field: the
        // keyboard stays, and the field has the focus again once the selection or its menu,
        // which copies from what has the focus, is done. The selection outlives the focus.
        if (mTriggerDown || mGripDown || gMenuHolder->hasVisibleMenu())
        {
            return;
        }
        field->setFocus(true);
        focus = field;
    }
    const bool shown = panelShown() && mKeyboardWanted && focus && focus->acceptsTextInput(); // the panel, or windows of it
    if (!shown)
    {
        if (mKeyboardShown)
        {
            mKeyboard.reset();
        }
        mKeyboardShown = false;
        mKeyboardWanted = mKeyboardWanted && mTriggerDown; // the field may take the focus as the press ends
        mDragHand = mRepeatHand = -1;
        return;
    }
    // A field outside any window (the chat bar) stands for its window.
    const LLView* window = gFloaterView->getParentFloater(focus);
    window = window ? window : focus;
    // Not as the focus goes to another window by itself: that may not even be shown.
    if (!mKeyboardShown || (window != mKeyboardWindow.get() && mTriggerDown && mTriggerOnPanel))
    {
        clearKeyboard(window, placeKeyboard(window));
        rollKeyboard(window);
        mKeyboardWindow = window->getHandle();
        mKeyboardGlide = GLIDE_NONE;
    }
    mKeyboardShown = true;
    mKeyboardField = focus->getHandle();
    mKeyboard.update();
}

// Puts the keyboard low in front of `window` as the panel is now: at its usual height, or the
// one it was last dropped at; for a window above the eyes' level, as much higher. Returns how
// far clearKeyboard() may take it down at first.
F32 LLViewerVR::placeKeyboard(const LLView* window)
{
    return keyboardPlace(window, mPanelCentre, mPanelRot, mKeyboardCentre, mKeyboardRot, mKeyboardRaise);
}

// placeKeyboard() for the panel at `centre`, `rot`: the keyboard's `keyboard_centre`,
// `keyboard_rot`, and how far it went up for a high window, `raise`.
F32 LLViewerVR::keyboardPlace(const LLView* window, const float centre[3], const float rot[4], float keyboard_centre[3], float keyboard_rot[4],
                              F32& raise) const
{
    // Low in front of the window, see KEYBOARD_BELOW.
    const float UP[3] = { 0.f, 1.f, 0.f };
    F32 dx = 0.f, dy = 0.f;
    windowOffset(window, dx, dy);
    float eyes[3], to_window[3], ahead[3];
    panelPoint(centre, rot, panelRadius(), dx, dy, to_window);
    for (S32 i = 0; i < 3; ++i)
    {
        eyes[i] = (mEyes[0].pos[i] + mEyes[1].pos[i]) / 2.f;
        to_window[i] -= eyes[i];
    }
    direction(headingOf(to_window), -KEYBOARD_BELOW, ahead);
    placeAlong(eyes, ahead, mKeyboardAhead, 0.f, 0.f, keyboard_centre, keyboard_rot);
    float slope[3];
    rotate(keyboard_rot, UP, slope);
    // The line of text goes on top: with it the keys come up where they do without it.
    const F32 pixel = mKeyboardWidth / LLVRKeyboard::WIDTH;
    const F32 text_line = (KEYBOARD_RAISE * LLVRKeyboard::HEIGHT + (LLVRKeyboard::height() - LLVRKeyboard::HEIGHT) / 2.f) * pixel;
    LLVector3 from_eyes;
    for (S32 i = 0; i < 3; ++i)
    {
        keyboard_centre[i] += slope[i] * text_line;
        from_eyes.mV[i] = keyboard_centre[i] - eyes[i];
    }
    // That is its usual height; or the one it was last dropped at. Well below the usual it
    // leans back more, to be read and pointed at from above.
    const F32 heading = headingOf(from_eyes.mV), usual = -pitchOf(from_eyes.mV);
    const F32 below = mKeyboardBelow > 0.f ? mKeyboardBelow : usual;
    float down[3], lean[3];
    direction(heading, -below, down);
    for (S32 i = 0; i < 3; ++i)
    {
        keyboard_centre[i] = eyes[i] + down[i] * mKeyboardAhead;
    }
    direction(heading, -llmax(KEYBOARD_LEAN, below - KEYBOARD_DROP), lean);
    facing(lean, keyboard_rot);
    // A window above the eyes' level (the panel followed a look up) takes it up as far, turned
    // along: it stayed low, far below the window, and from 15 degrees up the gap grew (Sinan).
    raise = llmax(pitchOf(to_window), 0.f);
    turnUp(eyes, heading, raise, keyboard_centre, keyboard_rot);
    return llmax(usual + KEYBOARD_DROP - below, 0.f);
}

// CosyVRPanelFollow: as the panel glides in front of the eyes, the keyboard comes along under
// the window typed in, to where it would come up there (it stayed behind, Sinan). Once the
// panel is there, the window clears it as when it comes up. It moves with the place it goes
// to, while how far it was from there wears off as fast as the panel glides (gliding after
// the panel instead, it fell 50 degrees behind on a large turn). It holds still while a key is
// held down or a word swiped, and a hand taking it ends the glide.
void LLViewerVR::followKeyboard()
{
    const LLView* window = mKeyboardWindow.get();
    if (!mKeyboardShown || !window || mDragHand >= 0)
    {
        mKeyboardGlide = GLIDE_NONE;
        return;
    }
    if (mPanelFollowing && mKeyboardGlide != GLIDE_FOLLOW)
    {
        mKeyboardGlide = GLIDE_START;
    }
    if (mKeyboardGlide == GLIDE_NONE)
    {
        return;
    }
    if ((mTriggerDown && mTriggerOnKeyboard) || (mZoomDown && mZoomOnKeyboard))
    {
        mKeyboardGlide = GLIDE_START; // from where it was held, once let go
        return;
    }
    float eyes[3];
    for (S32 i = 0; i < 3; ++i)
    {
        eyes[i] = (mEyes[0].pos[i] + mEyes[1].pos[i]) / 2.f;
    }
    F32 at[6], to[6];
    poseOf(eyes, mKeyboardCentre, mKeyboardRot, at);
    if (mKeyboardGlide != GLIDE_SETTLE)
    {
        const F32 most = placeKeyboard(window);
        if (!mPanelFollowing)
        {
            clearKeyboard(window, most); // the panel is there
        }
        rollKeyboard(window);
        std::copy(mKeyboardCentre, mKeyboardCentre + 3, mKeyboardToCentre);
        std::copy(mKeyboardRot, mKeyboardRot + 4, mKeyboardToRot);
    }
    poseOf(eyes, mKeyboardToCentre, mKeyboardToRot, to);
    if (mKeyboardGlide == GLIDE_START || (mKeyboardGlide == GLIDE_FOLLOW && !mPanelFollowing))
    {
        for (S32 i = 0; i < 6; ++i)
        {
            mKeyboardOffset[i] = i == 0 || i == 3 || i == 5 ? headingChange(to[i], at[i]) : at[i] - to[i];
        }
        mKeyboardGlide = mPanelFollowing ? GLIDE_FOLLOW : GLIDE_SETTLE;
    }
    const F32 keep = 1.f - lowPass(PANEL_FOLLOW_RATE, llmin((F32)gFrameIntervalSeconds, 0.1f));
    F32 left = 0.f;
    for (S32 i = 0; i < 6; ++i)
    {
        mKeyboardOffset[i] *= keep;
        to[i] += mKeyboardOffset[i];
        left = llmax(left, fabsf(mKeyboardOffset[i]));
    }
    placePose(eyes, to, mKeyboardCentre, mKeyboardRot);
    if (mKeyboardGlide == GLIDE_SETTLE && left < 0.001f) // a millimetre, or as much of a radian: there
    {
        std::copy(mKeyboardToCentre, mKeyboardToCentre + 3, mKeyboardCentre);
        std::copy(mKeyboardToRot, mKeyboardToRot + 4, mKeyboardRot);
        mKeyboardGlide = GLIDE_NONE;
    }
}

// The keyboard has just come up to type in `window`: sees to it that the window's bottom
// shows above it. The keyboard goes down by `most` at first, see KEYBOARD_DROP; the window goes
// up no further than its middle at the eyes' level.
// shortcut: the panel still up for another window keeps turning about that one's axis; a window
// well aside of it rises a little less. Turn it back first if that is ever seen.
void LLViewerVR::clearKeyboard(const LLView* window, F32 most)
{
    const LLRect raw = gViewerWindow->getWindowRectRaw();
    if (raw.getWidth() <= 0)
    {
        return;
    }
    float eyes[3], centre[3], rot[4];
    for (S32 i = 0; i < 3; ++i)
    {
        eyes[i] = (mEyes[0].pos[i] + mEyes[1].pos[i]) / 2.f;
    }
    // The window where it is without the lift: the panel may still be on its way down.
    std::copy(mPanelCentre, mPanelCentre + 3, centre);
    std::copy(mPanelRot, mPanelRot + 4, rot);
    turnUp(mLiftEyes, mLiftHeading, -mLift, centre, rot);
    F32 heading = 0.f;
    const F32 drop = clearance(window, centre, rot, most, mKeyboardCentre, mKeyboardRot, mLiftTo, heading);
    if (mLift == 0.f)
    {
        mLiftHeading = heading;
        std::copy(eyes, eyes + 3, mLiftEyes);
    }
    LL_INFOS("VR") << "Keyboard up" << (mKeyboardBelow > 0.f ? " at its kept height" : "") << ", " << drop * RAD_TO_DEG << " deg lower, panel "
                   << mLiftTo * RAD_TO_DEG << " deg up" << LL_ENDL;
}

// clearKeyboard() with the panel at `centre`, `rot` (no lift), the keyboard at `keyboard_centre`:
// takes the keyboard down, and gives how far the panel is to go up round the eyes, `lift`,
// about the level axis across the window's `heading`. Returns how far the keyboard went down.
F32 LLViewerVR::clearance(const LLView* window, const float centre[3], const float rot[4], F32 most, float keyboard_centre[3],
                          const float keyboard_rot[4], F32& lift, F32& heading) const
{
    lift = heading = 0.f;
    const LLRect raw = gViewerWindow->getWindowRectRaw();
    if (raw.getWidth() <= 0)
    {
        return 0.f;
    }
    float eyes[3], unused[4] = { 0.f, 0.f, 0.f, 1.f };
    for (S32 i = 0; i < 3; ++i)
    {
        eyes[i] = (mEyes[0].pos[i] + mEyes[1].pos[i]) / 2.f;
    }
    const LLVector2 scale = gViewerWindow->getDisplayScale();
    const LLRect r = window->calcScreenRect(); // UI units
    const F32 pixel = mPanelWidth / raw.getWidth();
    F32 dx = 0.f, dy = 0.f;
    windowOffset(window, dx, dy);
    const Seen seen = seenFrom(eyes, centre, rot, panelRadius(), dx, dy, r.getHeight() * scale.mV[VY] * pixel);
    auto keyboard = [&]()
    {
        return seenFrom(eyes, keyboard_centre, keyboard_rot, 0.f, 0.f, 0.f, mKeyboardWidth * LLVRKeyboard::height() / LLVRKeyboard::WIDTH);
    };
    F32 drop = llmin(llmax(keyboard().top + KEYBOARD_GAP - seen.bottom, 0.f), most);
    turnUp(eyes, seen.heading, -drop, keyboard_centre, unused); // it leans back as much as before
    const Seen dropped = keyboard();
    F32 rest = dropped.top + KEYBOARD_GAP - seen.bottom;
    lift = rest > LIFT_LEAST ? llclamp(-seen.middle, 0.f, rest) : 0.f;
    rest -= lift;
    if (rest > LIFT_LEAST)
    {
        const F32 more = llclamp(KEYBOARD_LOWEST + dropped.middle, 0.f, rest);
        turnUp(eyes, seen.heading, -more, keyboard_centre, unused);
        drop += more;
    }
    heading = seen.heading;
    return drop;
}

// The keyboard placed under `window` (placeKeyboard(), clearKeyboard()) turns round the line
// of sight to the window's middle as far as the window leans: on a panel tilted up or down to
// follow the eyes, a window off its middle leans to one side, and the keyboard under it stood
// level, askew to it (Sinan). So it stands under the window's bottom edge, along it.
void LLViewerVR::rollKeyboard(const LLView* window)
{
    F32 dx = 0.f, dy = 0.f;
    windowOffset(window, dx, dy);
    const F32 radius = panelRadius();
    const F32 arc = radius > 0.f ? dx / radius : 0.f;
    const float along[3] = { cosf(arc), 0.f, sinf(arc) }; // its +X there, see panelPoint()
    float eyes[3], middle[3], across[3], centre[3], rot[4];
    for (S32 i = 0; i < 3; ++i)
    {
        eyes[i] = (mEyes[0].pos[i] + mEyes[1].pos[i]) / 2.f;
    }
    // Where the lift takes the window (liftPanel()): it goes straight up, and leaning it went
    // a little aside of the keyboard.
    std::copy(mPanelCentre, mPanelCentre + 3, centre);
    std::copy(mPanelRot, mPanelRot + 4, rot);
    turnUp(mLiftEyes, mLiftHeading, mLiftTo - mLift, centre, rot);
    panelPoint(centre, rot, radius, dx, dy, middle);
    rotate(rot, along, across);
    turnAbout(eyes, sightOf(eyes, middle).mV, leanOf(eyes, middle, across), mKeyboardCentre, mKeyboardRot);
}

// Glides the panel up as far as clearKeyboard() asks, and back down once the keyboard is gone.
// The panel turns as a whole: a window moved on it instead drifts from its place, see
// giveRoomBack(). Whatever else moves the panel ends the lift (mLift = 0): it stays there.
// The panel keeps still under a laser that presses something on it, until a double click's
// second press is past, and under an open menu.
void LLViewerVR::liftPanel()
{
    if (!mKeyboardShown)
    {
        mLiftTo = 0.f;
    }
    if (mLift == mLiftTo || (mTriggerDown && mTriggerOnPanel) || (mGripDown && mGripOnPanel) || gMenuHolder->hasVisibleMenu()
        || (mClickTimer.getStarted() && mClickTimer.getElapsedTimeF32() < DOUBLE_CLICK_TIME))
    {
        return;
    }
    const F32 left = mLiftTo - mLift;
    const bool there = fabsf(left) < 0.001f;
    const F32 step = there ? left : left * lowPass(LIFT_RATE, llmin((F32)gFrameIntervalSeconds, 0.1f));
    turnUp(mLiftEyes, mLiftHeading, step, mPanelCentre, mPanelRot);
    mLift = there ? mLiftTo : mLift + step;
}

// Starts the zoom camera with its focus where the laser points. From the avatar's eyes the
// camera first steps back and up, behind the avatar as in a third person game, which also
// shows that the view is no longer the avatar's own. The camera turns to the focus; the
// tracking space is turned back by as much, so the view keeps facing where it did.
void LLViewerVR::startZoom()
{
    if (!mLaserValid)
    {
        return;
    }
    const LLVector3 focus = mWorldHit ? mWorldHitPos : mLaserStart + mLaserDir * ZOOM_FREE_DISTANCE;
    LLVector3 camera = mBaseOrigin;
    if (mFirstPerson)
    {
        camera += LLVector3(-mBaseYawCos, -mBaseYawSin, 0.f) * ZOOM_BACK + LLVector3::z_axis * ZOOM_UP;
    }
    const LLVector3 to_focus = focus - camera;
    if (to_focus.length() < 0.5f)
    {
        return;
    }
    mZoomYawOffset = fabsf(to_focus.mV[VX]) + fabsf(to_focus.mV[VY]) > 0.1f // straight above or below gives no heading
        ? atan2f(mBaseYawSin, mBaseYawCos) - atan2f(to_focus.mV[VY], to_focus.mV[VX]) : 0.f;
    gAgentCamera.setFocusOnAvatar(false, false);
    gAgentCamera.setCameraPosAndFocusGlobal(gAgent.getPosGlobalFromAgent(camera), gAgent.getPosGlobalFromAgent(focus), LLUUID::null);
    gAgentCamera.setCameraAnimating(false); // no glide
    mOwnZoom = true; // the view follows this camera, see beginEye()
}

// Trigger pressed while a hand's laser is on the keyboard: the handle starts a drag, a
// key or suggestion is typed (backspace repeats while held).
void LLViewerVR::pressKeyboard(S32 hand)
{
    const LLVRKeyboard::Hit hit = mKeyboardHit[hand];
    if (hand == 1 && !mKeyboard.swiping())
    {
        mKeyboard.swipeEnd(); // a right press not yet a swipe was a tap: its letter comes first
    }
    if (hit.part == LLVRKeyboard::HANDLE)
    {
        mDragHand = hand;
        mDragDistance = hand ? mLeftLaserLength : mLaserLength;
    }
    else if (hand == 0 && mKeyboard.swipeStart(hit, mKeyboardX[0], mKeyboardY[0]))
    {
        // the right trigger held over the letters swipes a word; see LLVRKeyboard::swipeEnd()
    }
    else
    {
        const LLVRKeyboard::EPress result = mKeyboard.press(hit, mKeyboardX[hand]);
        if (result == LLVRKeyboard::REPEATS)
        {
            mRepeatHand = hand;
            mRepeatHit = hit;
            mRepeatTimer.reset();
            mRepeatNext = KEY_REPEAT_DELAY;
        }
        else if (result == LLVRKeyboard::SETTINGS)
        {
            showSettings();
        }
    }
}

// The CosyVR settings (wrist menu, keyboard's settings key); where they go is settingsOpened().
void LLViewerVR::showSettings()
{
    LLFloaterReg::showInstance("cosyvr_settings", LLSD(), true);
}

// The CosyVR settings opened, from anywhere (the top menu too, which only shows the window).
// Over a hidden panel or the chat alone they come up without the rest of the panel, as a window
// opened from a menu does (see popUp()); the whole panel showing with them was not asked for.
void LLViewerVR::settingsOpened(LLFloater* settings)
{
    if (!mBackend.isInitialized())
    {
        return;
    }
    if (!mPanelVisible || mChatOnly)
    {
        if (!isPopped(settings))
        {
            popUp(settings);
        }
        else if (!mChatOnly)
        {
            placePanel(settings);
        }
    }
    else if (LLFloater* chat = chatFloater())
    {
        putBeside(chat, { settings }); // on the whole panel, once as it opens
    }
}

void LLViewerVR::releaseKeyboard(S32 hand)
{
    if (mDragHand == hand)
    {
        mDragHand = -1;
        // The next time it comes up, and the next session: this size, this far ahead and down.
        const LLVector3 from_eyes(mKeyboardCentre[0] - (mEyes[0].pos[0] + mEyes[1].pos[0]) / 2.f,
                                  mKeyboardCentre[1] - (mEyes[0].pos[1] + mEyes[1].pos[1]) / 2.f,
                                  mKeyboardCentre[2] - (mEyes[0].pos[2] + mEyes[1].pos[2]) / 2.f);
        mKeyboardAhead = llclamp(from_eyes.length(), PANEL_NEAR, PANEL_FAR);
        mKeyboardBelow = llclamp(mKeyboardRaise - pitchOf(from_eyes.mV), 1.f * DEG_TO_RAD, 80.f * DEG_TO_RAD); // as for a window ahead
        gSavedSettings.setF32("CosyVRKeyboardWidth", mKeyboardWidth);
        gSavedSettings.setF32("CosyVRKeyboardReach", mKeyboardAhead);
        gSavedSettings.setF32("CosyVRKeyboardBelow", mKeyboardBelow * RAD_TO_DEG);
    }
    if (mRepeatHand == hand)
    {
        mRepeatHand = -1;
    }
    if (hand == 0)
    {
        mKeyboard.swipeEnd();
    }
}

// Turns the controller state into the viewer's own walking, turning and mouse input.
void LLViewerVR::applyInput()
{
    // No new state from the headset (the runtime skipped a frame): keep what is held, so a
    // drag survives it. When VR is shutting down, let go of everything.
    if (!mInputFresh && mBackend.isAlive() && gSavedSettings.getBOOL("VREnabled"))
    {
        return;
    }
    const LLVRInput input = mInputFresh ? mInput : LLVRInput();
    mInputFresh = false;

    // Mouselook switches off the UI and the tools that click on things, and steers with the
    // mouse. VR has its own first person view (see beginEye()), so stay out of mouselook.
    if (mBackend.isInitialized() && gAgentCamera.getCameraMode() == CAMERA_MODE_MOUSELOOK)
    {
        gAgentCamera.changeCameraToThirdPerson(false);
    }
    if (mFirstPerson != mAttachmentsFirstPerson && isAgentAvatarValid())
    {
        // Hides or shows what is worn on the head; see the hook in updateAttachmentVisibility().
        mAttachmentsFirstPerson = mFirstPerson;
        gAgentAvatarp->updateAttachmentVisibility(gAgentCamera.getCameraMode());
    }
    // The teleport screen hides itself once faded out, in its draw(), and only the whole
    // panel draws it: with the chat alone or the panel hidden it stayed, unseen, and took
    // every click after a teleport (the arrival's dialog and the chat stood dead).
    if ((mChatOnly || !mPanelVisible) && gViewerWindow->getProgressView())
    {
        gViewerWindow->getProgressView()->endFadeToWorld();
    }

    // The menu button steps through the whole panel, the chat alone, and nothing.
    if (input.menu && !mMenuDown)
    {
        if (!mPanelVisible)
        {
            mPanelVisible = true;
            bringUpPanel();
        }
        else if (!mChatOnly)
        {
            // The panel stays where it is: the conversation window is seen where it just was.
            // The script dialogs open on the panel stay with it (see updatePopped()).
            mChatOnly = true;
            showChat();
            for (LLFloater* dialog : LLFloaterReg::getFloaterList("script_floater"))
            {
                if (dialog->isShown() && !dialog->getHost() && !isPopped(dialog))
                {
                    mPopped.push_back(dialog->getHandle());
                }
            }
        }
        else
        {
            mPanelVisible = mChatOnly = false;
        }
    }
    mMenuDown = input.menu;

    if (input.shot && !mShotDown)
    {
        requestScreenshot();
    }
    mShotDown = input.shot;

    // X held a moment recentres, once per hold.
    if (!input.recenter)
    {
        mRecenterTimer.stop();
        mRecentered = false;
    }
    else if (!mRecenterTimer.getStarted())
    {
        mRecenterTimer.start();
    }
    else if (!mRecentered && mRecenterTimer.getElapsedTimeF32() > RECENTER_HOLD)
    {
        mRecentered = true;
        recenter();
    }

    // B is the push to talk key, as the user set it up: held, or toggled.
    if (input.talk != mTalkDown)
    {
        mTalkDown = input.talk;
        LLVoiceClient::getInstance()->inputUserControlState(input.talk);
        if (input.talk)
        {
            buzz(0, PRESS_STRENGTH, PRESS_TIME);
        }
    }

    // A held aims the arc (updatePointer()); letting go teleports where it lands.
    if (!input.teleport && mTeleportDown && mArcValid)
    {
        LLVector3d target = gAgent.getPosGlobalFromAgent(mArcTarget);
        if (isAgentAvatarValid())
        {
            target.mdV[VZ] += gAgentAvatarp->getPelvisToFoot(); // the arc lands at the feet; the agent is at the pelvis
        }
        gAgent.teleportViaLocationLookAt(target);
        blink();
        buzz(0, PRESS_STRENGTH, PRESS_TIME);
    }
    if (!input.teleport)
    {
        mArcValid = false;
        mArc.clear();
    }
    mTeleportDown = input.teleport;

    // The left grip takes the panel only when held a moment: brushing it must not move it.
    if (!input.grab)
    {
        mGrabTimer.stop();
    }
    else if (!mGrabTimer.getStarted())
    {
        mGrabTimer.start();
    }
    mGrabLong = input.grab && mGrabTimer.getElapsedTimeF32() > GRAB_HOLD;
    if (mGrabLong && !mPanelVisible)
    {
        mPanelVisible = true; // updatePointer() then carries it on the laser
        mChatOnly = false;
    }
    if (chatInSight())
    {
        mUnread = false;
    }
    // A context menu shown on the hidden panel goes with the panel once it closes.
    if (mMenuOnly && (mPanelVisible || (!mGripDown && !gMenuHolder->hasVisibleMenu() && !gFocusMgr.getTopCtrl())))
    {
        mMenuOnly = false;
    }
    updatePopped();

    // Left stick walks and strafes, like the arrow keys, and pushed all the way runs. Walking
    // brings a zoomed camera back to the avatar. With CosyVR's own zoom, that push only brings
    // it back; the avatar walks once the stick has been let go.
    const bool pushed = fabsf(input.move[1]) > WALK_ON || fabsf(input.move[0]) > WALK_ON;
    if (pushed && mOwnZoom && !gAgentCamera.getFocusOnAvatar())
    {
        mZoomLeaving = true;
        // Without reset_axes: in third person, focusing back on the avatar turns it to where the
        // camera looks, and its turn-in-place animation moved the eyes a few cm (v0.6.21). The
        // rest of what that reset does, by hand: the focus back to the head, the look-at cleared.
        gAgentCamera.setFocusGlobal(LLVector3d::zero);
        gAgentCamera.setFocusOnAvatar(true, false, false);
        gAgentCamera.resetView(true, false, false);
    }
    else if (!pushed)
    {
        mZoomLeaving = false;
    }
    const bool walk = !mZoomLeaving && fabsf(input.move[1]) > WALK_ON, strafe = !mZoomLeaving && fabsf(input.move[0]) > WALK_ON;
    const bool all_the_way = (walk || strafe) && sqrtf(input.move[0] * input.move[0] + input.move[1] * input.move[1]) > RUN_ON
                             && !gAgent.getFlying();
    if (!all_the_way)
    {
        mRunTimer.stop();
    }
    else if (!mRunTimer.getStarted())
    {
        mRunTimer.start();
    }
    const bool run = all_the_way && mRunTimer.getElapsedTimeF32() > RUN_HOLD;
    if (run != mRunning)
    {
        mRunning = run;
        run ? gAgent.setTempRun() : gAgent.clearTempRun();
        if (run)
        {
            buzz(1, PRESS_STRENGTH, PRESS_TIME); // felt in the walking hand: now running
        }
    }
    static LLCachedControl<S32> walk_direction(gSavedSettings, "CosyVRWalkDirection", 0);
    if ((walk || strafe) && mFirstPerson && isAgentAvatarValid() && !gAgentAvatarp->isSitting())
    {
        // Forward is where the head looks (CosyVRWalkDirection 0) or the walking hand points
        // (1), not where the avatar happened to face: turn the avatar there, and the tracking
        // space back by as much so that the view stays put.
        const bool by_hand = walk_direction == 1 && input.left_aim_valid;
        const float forward[3] = { 0.f, 0.f, -1.f };
        float rotated[3];
        rotate(by_hand ? input.left_aim_rot : mEyes[0].rot, forward, rotated);
        LLVector3 look = toAgent(trackingToLocal(rotated));
        look.mV[VZ] = 0.f;
        if (look.normalize() > 0.3f) // looking straight up or down gives no heading
        {
            const F32 base = atan2f(mBaseYawSin, mBaseYawCos);
            gAgent.resetAxes(look);
            mYawOffset = base - atan2f(look.mV[VY], look.mV[VX]);
        }
    }
    if (walk)
    {
        gAgent.moveAt(input.move[1] > 0.f ? 1 : -1, false);
    }
    if (strafe)
    {
        gAgent.moveLeft(input.move[0] > 0.f ? -1 : 1);
    }
    if ((walk || strafe) && !gAgentCamera.getFocusOnAvatar())
    {
        gAgentCamera.resetView(true, false, false);
    }

    // Left trigger, while the left laser is on the on-screen keyboard, works it like the right.
    // Otherwise it is the Alt key of the mouse camera: pressing it while the laser is on an
    // object or avatar makes that the camera's focus, and while it is held the right stick
    // zooms and orbits. The view stays there (showing the own avatar) until the avatar walks.
    // shortcut: the laser's world hit does not include terrain; over bare ground the focus is
    // a point along the laser instead, and it does not follow the laser.
    updateKeyboard();
    followKeyboard();
    liftPanel();
    if (input.zoom != mZoomDown)
    {
        mZoomDown = input.zoom;
        if (input.zoom)
        {
            mZoomOnKeyboard = mKeyboardHit[1].part != LLVRKeyboard::NONE;
            mZoomStarted = false;
            mZoomTimer.reset();
        }
        if (mZoomOnKeyboard)
        {
            input.zoom ? pressKeyboard(1) : releaseKeyboard(1);
            if (input.zoom)
            {
                buzz(1, PRESS_STRENGTH, PRESS_TIME);
            }
        }
    }
    // A press alone does nothing; held a moment, it starts the zoom.
    if (input.zoom && !mZoomOnKeyboard && !mZoomStarted && mZoomTimer.getElapsedTimeF32() > ZOOM_HOLD)
    {
        mZoomStarted = true;
        startZoom();
    }

    // Right stick: sideways turns in steps, one step per push, or smoothly (CosyVRSmoothTurn) at
    // a rate that grows with the push past the dead zone; up and down is jump/fly up
    // and crouch/fly down like Page Up and Page Down, and held up it starts flying.
    const F32 x = input.turn[0], y = input.turn[1];
    const bool zooming = input.zoom && !mZoomOnKeyboard && mZoomStarted && !gAgentCamera.getFocusOnAvatar();
    const bool stick_free = !mGrabbing && !zooming && mDragHand < 0;
    // CosyVR's own zoom camera, let go: it stays put while the avatar turns under it, so a
    // snap turn needs no blink; and the right stick does not end it (jump and crouch would).
    const bool zoom_view = mOwnZoom && !gAgentCamera.getFocusOnAvatar();
    if (zooming && !mGrabbing && fabsf(x) < STICK_OFF && mWorldHit)
    {
        // While held, the focus follows the laser: zoom in to the top of a tree after pressing
        // at its foot. Not while orbiting, where the laser sweeps past the focus. The camera
        // stays put but turns to the new focus; turning the tracking space back by as much
        // keeps the view (and the laser's hit) still, which would otherwise feed back.
        const LLVector3 focus = gAgent.getPosAgentFromGlobal(gAgentCamera.getFocusTargetGlobal());
        const LLVector3 to_old = focus - mBaseOrigin, to_new = mWorldHitPos - mBaseOrigin;
        auto level = [](const LLVector3& v) { return sqrtf(v.mV[VX] * v.mV[VX] + v.mV[VY] * v.mV[VY]); };
        if ((mWorldHitPos - focus).length() > ZOOM_RETARGET && to_new.length() > 0.5f
            && level(to_old) > 0.1f && level(to_new) > 0.1f) // straight above or below gives no heading
        {
            mZoomYawOffset += atan2f(to_old.mV[VY], to_old.mV[VX]) - atan2f(to_new.mV[VY], to_new.mV[VX]);
            gAgentCamera.setCameraPosAndFocusGlobal(gAgent.getPosGlobalFromAgent(mBaseOrigin),
                                                    gAgent.getPosGlobalFromAgent(mWorldHitPos), LLUUID::null);
            gAgentCamera.setCameraAnimating(false);
        }
    }
    if (zooming && !mGrabbing)
    {
        const F32 step = ZOOM_RATE * llmin((F32)gFrameIntervalSeconds, 0.1f);
        if (fabsf(y) > STICK_OFF)
        {
            gAgentCamera.cameraZoomIn(expf(-y * step));
        }
        if (fabsf(x) > STICK_OFF)
        {
            gAgentCamera.cameraOrbitAround(-x * step);
        }
    }
    static LLCachedControl<bool> smooth_turn(gSavedSettings, "CosyVRSmoothTurn", false);
    if (fabsf(x) < STICK_OFF)
    {
        mTurned = false;
    }
    else if (smooth_turn)
    {
        if (stick_free && fabsf(x) >= fabsf(y))
        {
            const F32 push = (fabsf(x) - STICK_OFF) / (1.f - STICK_OFF);
            gAgent.yaw((x > 0.f ? -1.f : 1.f) * push * smoothTurnRate() * llmin((F32)gFrameIntervalSeconds, 0.1f));
        }
    }
    else if (stick_free && !mTurned && fabsf(x) > STICK_ON && fabsf(x) >= fabsf(y))
    {
        mTurned = true;
        gAgent.yaw(x > 0.f ? -snapTurn() : snapTurn());
        mSnapped = true;
        if (!zoom_view)
        {
            blink();
        }
    }
    // gAgent.moveUp() brings the camera back to the avatar.
    const bool vertical = stick_free && !zoom_view && fabsf(y) > STICK_ON && fabsf(y) > fabsf(x);
    if (vertical)
    {
        gAgent.moveUp(y > 0.f ? 1 : -1);
    }
    if (!vertical || y < 0.f)
    {
        mUpHeld = mFlyTried = false;
    }
    else if (!mUpHeld)
    {
        mUpHeld = true;
        mUpTimer.reset();
    }
    else if (!mFlyTried && mUpTimer.getElapsedTimeF32() > FLY_HOLD)
    {
        mFlyTried = true; // once per push: where flying is not allowed, each try complains
        if (!gAgent.getFlying())
        {
            gAgent.setFlying(true);
        }
    }

    // Trigger is the left mouse button, grip the right one. On the panel they go through
    // the UI like a mouse click at that spot; elsewhere straight to the current tool, whose
    // pick then follows the laser (overridePickRay). A release takes the route its press took.
    LLWindow* window = gViewerWindow->getWindow();
    const MASK mask = gKeyboard ? gKeyboard->currentMask(true) : MASK_NONE;
    const LLCoordGL pointer(mPointerX, mPointerY);
    const bool on_keyboard = mKeyboardHit[0].part != LLVRKeyboard::NONE;
    const bool on_panel = mInput.aim_valid && mPanelHit;
    static S32 sLastX = -1, sLastY = -1;
    if (on_panel && (mPointerX != sLastX || mPointerY != sLastY))
    {
        sLastX = mPointerX;
        sLastY = mPointerY;
        gViewerWindow->handleMouseMove(window, pointer, mask);
    }

    const S32 mouse_x = gViewerWindow->getCurrentMouseX();
    const S32 mouse_y = gViewerWindow->getCurrentMouseY();
    if (input.trigger != mTriggerDown)
    {
        bool second_click = false;
        mTriggerDown = input.trigger;
        if (input.trigger)
        {
            mTriggerOnWrist = mWristItem >= 0;
            mTriggerOnKeyboard = on_keyboard;
            mTriggerOnPanel = on_panel;
            if (on_keyboard || on_panel)
            {
                buzz(0, PRESS_STRENGTH, PRESS_TIME);
            }
            // A press beside an open menu closes it, as a click beside it does on the screen,
            // and does nothing else: the menu holder never sees presses into the world.
            mTriggerClosedMenu = !mTriggerOnWrist && !on_keyboard && !on_panel && gMenuHolder->hasVisibleMenu();
            if (mTriggerClosedMenu)
            {
                gMenuHolder->hideMenus();
            }
        }
        if (!mTriggerOnKeyboard && !mTriggerOnWrist)
        {
            mPressTimer.start(); // the release too: menu items act on it
        }
        if (mTriggerOnWrist)
        {
            if (input.trigger)
            {
                pressWrist(); // which vibrates itself
            }
        }
        else if (mTriggerOnKeyboard)
        {
            input.trigger ? pressKeyboard(0) : releaseKeyboard(0);
        }
        else if (mTriggerClosedMenu)
        {
            // nothing more, see the press above
        }
        else if (mTitleDrag)
        {
            mTitleDrag = input.trigger; // the release ends it
        }
        else if (!mTriggerOnPanel)
        {
            if (LLTool* tool = LLToolMgr::getInstance()->getCurrentTool())
            {
                input.trigger ? tool->handleMouseDown(mouse_x, mouse_y, mask) : tool->handleMouseUp(mouse_x, mouse_y, mask);
            }
        }
        else if (!input.trigger)
        {
            gViewerWindow->handleMouseUp(window, pointer, mask);
        }
        else if (mClickTimer.getStarted() && mClickTimer.getElapsedTimeF32() < DOUBLE_CLICK_TIME
                 && abs(mPointerX - mClickX) <= DOUBLE_CLICK_SLOP && abs(mPointerY - mClickY) <= DOUBLE_CLICK_SLOP)
        {
            // The second press of a double click, as the window system would report it. At
            // the first click's spot: a hand does not hold the laser still between the two.
            mClickTimer.stop();
            second_click = true;
            gViewerWindow->handleDoubleClick(window, LLCoordGL(mClickX, mClickY), mask);
        }
        else
        {
            mClickTimer.start();
            mClickX = mPointerX;
            mClickY = mPointerY;
            gViewerWindow->handleMouseDown(window, pointer, mask);
        }
        // (The second press of a double click selects a word and takes no mouse: the first one told.)
        if (input.trigger && mTriggerOnPanel && !mTriggerOnWrist && !mTriggerOnKeyboard && !mTriggerClosedMenu && !second_click)
        {
            LLView* title = nullptr;
            const Pressed pressed = pressedOn(&title);
            if (pressed == Pressed::TITLE)
            {
                mLift = mLiftTo = 0.f; // a window moved by hand stays there: see liftPanel()
            }
            if (pressed != Pressed::TITLE && pressed != Pressed::COPYING) // these leave the keyboard as it is
            {
                mKeyboardWanted = pressed == Pressed::TEXT;
            }
            if (pressed == Pressed::TITLE && (mChatOnly || !mPanelVisible) && startTitleDrag(title))
            {
                gFocusMgr.setMouseCapture(nullptr); // the panel goes round the eyes, not the window across it
            }
        }
    }
    if (input.grip != mGripDown)
    {
        mGripDown = input.grip;
        if (input.grip)
        {
            mGripOnKeyboard = on_keyboard; // nothing to click there
            mGripOnPanel = on_panel;
            mMenuOnly = !mPanelVisible; // the context menu opens on the panel, alone if it was hidden
            mMenuPlaced = true;         // the world's menu below may need placing
            if (on_panel)
            {
                buzz(0, PRESS_STRENGTH, PRESS_TIME);
            }
        }
        if (!mGripOnKeyboard)
        {
            mPressTimer.start();
        }
        if (mGripOnPanel)
        {
            input.grip ? gViewerWindow->handleRightMouseDown(window, pointer, mask)
                       : gViewerWindow->handleRightMouseUp(window, pointer, mask);
        }
        else if (LLTool* tool = mGripOnKeyboard ? nullptr : LLToolMgr::getInstance()->getCurrentTool())
        {
            // The pick follows the laser whatever the point; the point is where the menu
            // opens: where the eyes look on the panel, or its middle, not where the laser
            // last left the panel, out of sight. It is kept in from the edges by the pie's
            // popped-up size (see drawChatOnly()), which Firestorm does not keep in, and the
            // pie was cut off at the panel's edge.
            S32 x = gViewerWindow->getWindowWidthRaw() / 2, y = gViewerWindow->getWindowHeightRaw() / 2;
            const bool seen = gazePoint(x, y);
            const LLVector2 scale = gViewerWindow->getDisplayScale();
            x = ll_round(x / scale.mV[VX]);
            y = ll_round(y / scale.mV[VY]);
            const LLRect menus = LLMenuGL::sMenuContainer->getMenuRect();
            const S32 in_x = llclamp(x, menus.mLeft + PIE_POPPED_RADIUS, menus.mRight - PIE_POPPED_RADIUS);
            const S32 in_y = llclamp(y, menus.mBottom + PIE_POPPED_RADIUS, menus.mTop - PIE_POPPED_RADIUS);
            if (input.grip)
            {
                mMenuPlaced = mPanelVisible && seen && in_x == x && in_y == y;
            }
            input.grip ? tool->handleRightMouseDown(in_x, in_y, mask) : tool->handleRightMouseUp(in_x, in_y, mask);
        }
    }
    // The menu the right grip opened on the world, on a hidden panel, off where the eyes look
    // on the panel, or moved in from its edge: the panel comes to where the eyes look, with
    // the menu in the middle of the view. It may open a moment after the press; a release
    // with none open leaves the panel's own menus opened later where they are.
    if (!mMenuPlaced && gMenuHolder->hasVisibleMenu())
    {
        mMenuPlaced = true;
        placePanel(gMenuHolder->getVisibleMenu());
    }
    else if (!mMenuPlaced && !mGripDown)
    {
        mMenuPlaced = true;
    }

    // A light tick as a laser moves onto a key, a wrist menu item, or a button or menu item
    // of the panel.
    for (S32 hand = 0; hand < 2; ++hand)
    {
        if (mKeyboardHit[hand].part != LLVRKeyboard::NONE && !(mKeyboardHit[hand] == mHoverKey[hand]))
        {
            buzz(hand, TICK_STRENGTH, TICK_TIME);
        }
        mHoverKey[hand] = mKeyboardHit[hand];
    }
    if (mWristItem >= 0 && mWristItem != mHoverWrist)
    {
        buzz(0, TICK_STRENGTH, TICK_TIME);
    }
    mHoverWrist = mWristItem;
    const LLView* hover = on_panel ? controlAt(mPointerX, mPointerY) : nullptr;
    if (hover && hover != mHoverView)
    {
        buzz(0, TICK_STRENGTH, TICK_TIME);
    }
    mHoverView = hover;

    // Backspace held down repeats, as on a real keyboard.
    if (mRepeatHand >= 0 && mRepeatTimer.getElapsedTimeF32() > mRepeatNext)
    {
        mKeyboard.press(mRepeatHit);
        mRepeatNext += KEY_REPEAT_INTERVAL;
    }

    // Again, for the windows the presses above opened: they were drawn for a frame where they
    // were last left, over the conversation, before they went beside it (Sinan). The one above
    // stays: the presses need the notices where they were drawn, see arrangePopped().
    updatePopped();
}
