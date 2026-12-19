/**
 * @file llvrlanguage.cpp
 * @brief CosyVR: CosyVR's own language and the keyboard layouts, and the CosyVR settings window.
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * CosyVR Viewer, following the P373R VR Mod's approach. LGPL 2.1, see LICENSE.
 * $/LicenseInfo$
 */

#include "llviewerprecompiledheaders.h"

#include "llvrlanguage.h"

#include "llbutton.h"
#include "llcheckboxctrl.h"
#include "llcombobox.h"
#include "lldir.h"
#include "llfloater.h"
#include "llfloaterreg.h"
#include "llmenugl.h"
#include "llnotificationsutil.h"
#include "llsdserialize.h"
#include "llsdutil.h"
#include "llsliderctrl.h"
#include "lltextbox.h"
#include "llui.h"
#include "llviewercontrol.h"
#include "llviewermenu.h"
#include "llviewerVR.h"
#include "llvrkeyboard.h"

#include <fstream>

namespace
{
    std::vector<LLVRLanguage::Language> load()
    {
        std::vector<LLVRLanguage::Language> languages;
        const std::string path = gDirUtilp->getExpandedFilename(LL_PATH_APP_SETTINGS, "cosyvr_languages.xml");
        llifstream file(path.c_str(), std::ios::binary);
        LLSD data;
        if (!file.is_open() || LLSDSerialize::fromXML(data, file) == LLSDParser::PARSE_FAILURE || !data.isArray())
        {
            LL_WARNS("VR") << "Cannot read " << path << ": CosyVR texts show as their keys, the keyboard is English" << LL_ENDL;
        }
        for (const LLSD& entry : llsd::inArray(data))
        {
            LLVRLanguage::Language language;
            language.code = entry["code"].asString();
            language.name = entry["name"].asString();
            for (const LLSD& row : llsd::inArray(entry["keyboard"]))
            {
                language.keyboard.push_back(row.asString());
            }
            if (!language.keyboard.empty() && language.keyboard.size() != 3)
            {
                LL_WARNS("VR") << "Keyboard of " << language.code << " needs three rows; left out" << LL_ENDL;
                language.keyboard.clear();
            }
            for (const auto& text : llsd::inMap(entry["strings"]))
            {
                language.strings[text.first] = text.second.asString();
            }
            if (!language.code.empty())
            {
                languages.push_back(language);
            }
        }
        if (std::none_of(languages.begin(), languages.end(), [](const LLVRLanguage::Language& l) { return l.code == "en"; }))
        {
            languages.insert(languages.begin(), LLVRLanguage::Language{ "en", "English", { "qwertyuiop", "asdfghjkl", "zxcvbnm" }, {} });
        }
        return languages;
    }

    const LLVRLanguage::Language* find(const std::string& code)
    {
        for (const LLVRLanguage::Language& language : LLVRLanguage::all())
        {
            if (language.code == code)
            {
                return &language;
            }
        }
        return nullptr;
    }

    const LLVRLanguage::Language& english()
    {
        return *find("en"); // load() makes sure it is there
    }

    // The laser colours the settings offer, by the names CosyVRLaserColor stores; their texts
    // have the keys "laser_" + name.
    const char* const LASER_COLOURS[] = { "red", "orange", "yellow", "green", "blue", "purple", "white" };

    // The step turns the settings offer, in degrees.
    const S32 SNAP_ANGLES[] = { 15, 30, 45, 90 };

    // The CosyVR settings: CosyVR's language, the keyboard and the lasers on the left; turning,
    // comfort, walking, height and the panel on the right.
    class LLFloaterCosyVRSettings : public LLFloater
    {
    public:
        LLFloaterCosyVRSettings(const LLSD& key) : LLFloater(key) {}

        bool postBuild() override
        {
            getChild<LLComboBox>("language")->setCommitCallback([](LLUICtrl* ctrl, const LLSD&)
                                                                { gSavedSettings.setString("CosyVRLanguage", ctrl->getValue().asString()); });
            getChild<LLComboBox>("keyboard_layout")->setCommitCallback([this](LLUICtrl* ctrl, const LLSD&)
            {
                gSavedSettings.setString("CosyVRKeyboardLayout", ctrl->getValue().asString());
                showKeyboards();
            });
            for (const LLVRLanguage::Language& language : LLVRLanguage::all())
            {
                if (!language.keyboard.empty())
                {
                    getChild<LLCheckBoxCtrl>("keyboard_" + language.code)->setCommitCallback([this](LLUICtrl*, const LLSD&) { markKeyboards(); });
                }
            }
            getChild<LLComboBox>("vignette")->setCommitCallback([](LLUICtrl* ctrl, const LLSD&)
                                                                { gSavedSettings.setS32("CosyVRVignette", ctrl->getValue().asInteger()); });
            getChild<LLComboBox>("laser_colour")->setCommitCallback([](LLUICtrl* ctrl, const LLSD&)
                                                                    { gSavedSettings.setString("CosyVRLaserColor", ctrl->getValue().asString()); });
            getChild<LLComboBox>("snap_angle")->setCommitCallback([](LLUICtrl* ctrl, const LLSD&)
                                                                  { gSavedSettings.setS32("CosyVRSnapAngle", ctrl->getValue().asInteger()); });
            getChild<LLComboBox>("walk_direction")->setCommitCallback([](LLUICtrl* ctrl, const LLSD&)
                                                                      { gSavedSettings.setS32("CosyVRWalkDirection", ctrl->getValue().asInteger()); });
            getChild<LLComboBox>("eye_height")->setCommitCallback([](LLUICtrl* ctrl, const LLSD&)
                                                                  { gSavedSettings.setS32("CosyVREyeHeightMode", ctrl->getValue().asInteger()); });
            getChild<LLButton>("measure_height")->setCommitCallback([this](LLUICtrl*, const LLSD&) { measureHeight(); });
            // Enabled even with suggestions off, so words kept from before can still be deleted.
            getChild<LLButton>("forget_words")->setCommitCallback([](LLUICtrl*, const LLSD&)
            {
                LLNotificationsUtil::add("GenericAlertYesCancel", LLSD().with("MESSAGE", LLVRLanguage::text("forget_words_confirm")), LLSD(),
                                         [](const LLSD& notification, const LLSD& response)
                                         {
                                             if (LLNotificationsUtil::getSelectedOption(notification, response) != 0)
                                                 return;
                                             LLVRKeyboard::forgetLearned();
                                             LLNotificationsUtil::add("SystemMessageTip",
                                                                      LLSD().with("MESSAGE", LLVRLanguage::text("forget_words_done")));
                                         });
            });
            translate();
            return true;
        }

        void onOpen(const LLSD&) override { gVR.settingsOpened(this); }

        void translate()
        {
            setTitle(LLVRLanguage::text("settings_title"));
            getChild<LLTextBox>("language_label")->setText(LLVRLanguage::text("language_label"));
            getChild<LLTextBox>("keyboard_label")->setText(LLVRLanguage::text("keyboard_label"));
            getChild<LLTextBox>("keyboards_label")->setText(LLVRLanguage::text("keyboards_label"));
            getChild<LLCheckBoxCtrl>("word_suggestions")->setLabel(LLVRLanguage::text("word_suggestions"));
            getChild<LLCheckBoxCtrl>("swipe_typing")->setLabel(LLVRLanguage::text("swipe_typing"));
            getChild<LLCheckBoxCtrl>("keyboard_text")->setLabel(LLVRLanguage::text("keyboard_text"));
            getChild<LLCheckBoxCtrl>("message_dot_private")->setLabel(LLVRLanguage::text("message_dot_private"));
            getChild<LLCheckBoxCtrl>("smooth_turn")->setLabel(LLVRLanguage::text("smooth_turn"));
            getChild<LLTextBox>("vignette_label")->setText(LLVRLanguage::text("vignette_label"));
            getChild<LLTextBox>("laser_colour_label")->setText(LLVRLanguage::text("laser_colour_label"));
            getChild<LLSliderCtrl>("laser_opacity")->setLabel(LLVRLanguage::text("laser_opacity"));
            for (const char* name : { "blink", "left_handed", "ignore_script_camera", "haptics", "show_controllers", "curved_panel",
                                      "panel_follow", "performance_preset" })
            {
                getChild<LLCheckBoxCtrl>(name)->setLabel(LLVRLanguage::text(name));
            }
            for (const char* name : { "snap_angle_label", "walk_direction_label", "eye_height_label" })
            {
                getChild<LLTextBox>(name)->setText(LLVRLanguage::text(name));
            }
            for (const char* name : { "turn_speed", "body_height" })
            {
                getChild<LLSliderCtrl>(name)->setLabel(LLVRLanguage::text(name));
            }
            getChild<LLButton>("measure_height")->setLabel(LLVRLanguage::text("measure_height"));
            getChild<LLButton>("forget_words")->setLabel(LLVRLanguage::text("forget_words"));

            LLComboBox* snap = getChild<LLComboBox>("snap_angle");
            snap->removeall();
            for (S32 degrees : SNAP_ANGLES)
            {
                snap->add(llformat("%d\xC2\xB0", degrees), LLSD(degrees)); // UTF-8 degree sign
            }
            snap->setValue(gSavedSettings.getS32("CosyVRSnapAngle"));
            LLComboBox* walk = getChild<LLComboBox>("walk_direction");
            walk->removeall();
            walk->add(LLVRLanguage::text("walk_head"), LLSD(0));
            walk->add(LLVRLanguage::text("walk_hand"), LLSD(1));
            walk->setValue(gSavedSettings.getS32("CosyVRWalkDirection"));
            LLComboBox* eye_height = getChild<LLComboBox>("eye_height");
            eye_height->removeall();
            eye_height->add(LLVRLanguage::text("eye_height_avatar"), LLSD(0));
            eye_height->add(LLVRLanguage::text("eye_height_mine"), LLSD(1));
            eye_height->setValue(gSavedSettings.getS32("CosyVREyeHeightMode"));

            LLComboBox* vignette = getChild<LLComboBox>("vignette");
            vignette->removeall();
            const char* const VIGNETTE_LEVELS[] = { "vignette_off", "vignette_low", "vignette_medium", "vignette_high" };
            for (S32 level = 0; level < 4; ++level)
            {
                vignette->add(LLVRLanguage::text(VIGNETTE_LEVELS[level]), LLSD(level));
            }
            vignette->setValue(gSavedSettings.getS32("CosyVRVignette"));
            LLComboBox* laser = getChild<LLComboBox>("laser_colour");
            laser->removeall();
            for (const char* colour : LASER_COLOURS)
            {
                laser->add(LLVRLanguage::text(std::string("laser_") + colour), LLSD(colour));
            }
            laser->setValue(gSavedSettings.getString("CosyVRLaserColor"));

            LLComboBox* language = getChild<LLComboBox>("language");
            LLComboBox* layout = getChild<LLComboBox>("keyboard_layout");
            language->removeall();
            layout->removeall();
            language->add(LLVRLanguage::text("same_as_viewer"), LLSD(""));
            layout->add(LLVRLanguage::text("same_as_language"), LLSD(""));
            for (const LLVRLanguage::Language& entry : LLVRLanguage::all())
            {
                language->add(entry.name, LLSD(entry.code));
                if (!entry.keyboard.empty())
                {
                    layout->add(entry.name, LLSD(entry.code));
                }
            }
            language->setValue(gSavedSettings.getString("CosyVRLanguage"));
            layout->setValue(gSavedSettings.getString("CosyVRKeyboardLayout"));
            showKeyboards();
        }

    private:
        // The keyboard languages' boxes as LLVRLanguage::keyboards() has them; the usual one stays.
        void showKeyboards()
        {
            const std::vector<const LLVRLanguage::Language*> keyboards = LLVRLanguage::keyboards();
            for (const LLVRLanguage::Language& language : LLVRLanguage::all())
            {
                if (!language.keyboard.empty())
                {
                    LLCheckBoxCtrl* box = getChild<LLCheckBoxCtrl>("keyboard_" + language.code);
                    box->set(std::find(keyboards.begin(), keyboards.end(), &language) != keyboards.end());
                    box->setEnabled(&language != &LLVRLanguage::keyboard());
                }
            }
        }

        // And from the boxes into the setting.
        void markKeyboards()
        {
            std::string codes;
            for (const LLVRLanguage::Language& language : LLVRLanguage::all())
            {
                if (!language.keyboard.empty() && getChild<LLCheckBoxCtrl>("keyboard_" + language.code)->get())
                {
                    codes += (codes.empty() ? "" : ",") + language.code;
                }
            }
            gSavedSettings.setString("CosyVRKeyboardLanguages", codes);
        }

        // Measured, the height is the user's own from now on.
        void measureHeight()
        {
            F32 height = 0.f;
            if (!gVR.measureHeight(height))
            {
                LLNotificationsUtil::add("SystemMessageTip", LLSD().with("MESSAGE", LLVRLanguage::text("height_not_measured")));
                return;
            }
            gSavedSettings.setF32("CosyVRBodyHeight", height);
            gSavedSettings.setS32("CosyVREyeHeightMode", 1);
            getChild<LLComboBox>("eye_height")->setValue(1);
            LLNotificationsUtil::add("SystemMessageTip",
                                     LLSD().with("MESSAGE", LLVRLanguage::text("height_measured") + llformat(" %.2f m", height)));
        }
    };

    // The CosyVR menu's items, by name; their texts have the same keys.
    const char* const MENU_ITEMS[] = { "CosyVR VR Headset", "CosyVR Screenshot", "CosyVR Settings" };
}

namespace LLVRLanguage
{
    const std::vector<Language>& all()
    {
        static const std::vector<Language> languages = load();
        return languages;
    }

    const Language& current()
    {
        static LLCachedControl<std::string> chosen(gSavedSettings, "CosyVRLanguage", "");
        const std::string code = std::string(chosen).empty() ? LLUI::getLanguage().substr(0, 2) : std::string(chosen);
        const Language* language = find(code);
        return language ? *language : english();
    }

    const Language& keyboard()
    {
        static LLCachedControl<std::string> chosen(gSavedSettings, "CosyVRKeyboardLayout", "");
        const Language* language = std::string(chosen).empty() ? &current() : find(chosen);
        return language && !language->keyboard.empty() ? *language : english();
    }

    std::vector<const Language*> keyboards()
    {
        static LLCachedControl<std::string> chosen(gSavedSettings, "CosyVRKeyboardLanguages", "");
        const std::string codes = ',' + (std::string(chosen).empty() ? current().code + ",en" : std::string(chosen)) + ',';
        std::vector<const Language*> languages;
        for (const Language& language : all())
        {
            if (!language.keyboard.empty() && (&language == &keyboard() || codes.find(',' + language.code + ',') != std::string::npos))
            {
                languages.push_back(&language);
            }
        }
        return languages;
    }

    std::string text(const std::string& key)
    {
        for (const Language* language : { &current(), &english() })
        {
            auto it = language->strings.find(key);
            if (it != language->strings.end())
            {
                return it->second;
            }
        }
        return key;
    }

    void apply()
    {
        for (const char* name : MENU_ITEMS)
        {
            if (LLMenuItemGL* item = gMenuHolder ? gMenuHolder->findChild<LLMenuItemGL>(name) : nullptr)
            {
                item->setLabel(text(name));
            }
        }
        if (LLMenuGL* menu = gMenuBarView ? gMenuBarView->findChildMenuByName("CosyVR", true) : nullptr)
        {
            menu->needsArrange(); // the labels' widths changed
        }
        if (LLFloaterCosyVRSettings* floater = LLFloaterReg::findTypedInstance<LLFloaterCosyVRSettings>("cosyvr_settings"))
        {
            floater->translate();
        }
    }

    void init()
    {
        static bool connected = false;
        if (!connected) // init_menus() runs again after a relog
        {
            connected = true;
            gSavedSettings.getControl("CosyVRLanguage")->getSignal()->connect([](LLControlVariable*, const LLSD&, const LLSD&) { apply(); });
        }
        apply();
    }

    void registerFloater()
    {
        LLFloaterReg::add("cosyvr_settings", "floater_cosyvr_settings.xml", &LLFloaterReg::build<LLFloaterCosyVRSettings>);
    }
}
