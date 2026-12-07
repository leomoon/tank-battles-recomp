#include "execution_policy_api.h"
#include "fps_overlay.h"
#include "player_settings.h"
#include "launcher/font5x7.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string_view>

namespace {
using Clock=std::chrono::steady_clock;
std::atomic<uint64_t> flips{0},presents{0};
std::mutex overlay_mutex;
constexpr unsigned visible_choices=5;
constexpr unsigned friends_min_width=224;
constexpr unsigned friends_min_height=145;
constexpr unsigned friends_editor_min_height=184;
constexpr unsigned friends_list_height=180;
struct Picker {
    InvitePicker kind=InvitePicker::friends;
    std::array<std::array<char,40>,visible_choices> choices{};
    unsigned count=0;
    unsigned selected=0;
    bool multiple=false;
    bool can_manage=false;
    bool manage_selected=false;
};
Picker picker;
std::shared_ptr<const FriendsPanelView> friends_view;
bool panel_active=false;
uint32_t panel_previous=0,panel_pressed=0;
bool panel_waits_for_release=false;
struct Toast {
    std::array<char,40> heading{};
    std::array<char,40> detail{};
    bool invitation=true;
    bool friend_request=false;
};
Toast toast;
std::deque<Toast> queued_toasts;
Clock::time_point toast_until{};
constexpr unsigned toast_height=43;
constexpr auto toast_duration=std::chrono::seconds(4);
void advance_toast(Clock::time_point now) {
    if (toast.heading[0] && now<toast_until) return;
    toast={};
    if (!queued_toasts.empty()) {toast=queued_toasts.front();queued_toasts.pop_front();toast_until=now+toast_duration;}
}
void queue_toast(const Toast& value) { // overlay_mutex held
    const auto now=Clock::now();advance_toast(now);
    const auto same=[&](const Toast& other) {
        return other.heading==value.heading && other.detail==value.detail &&
               other.invitation==value.invitation && other.friend_request==value.friend_request;
    };
    if (same(toast) || std::any_of(queued_toasts.begin(),queued_toasts.end(),same)) return;
    if (!toast.heading[0]) {toast=value;toast_until=now+toast_duration;}
    else if (queued_toasts.size()<16) queued_toasts.push_back(value);
}
std::atomic<bool>& enabled() {
    static std::atomic<bool> value{[] {const char* e=std::getenv("TB_FPS_OVERLAY");return e && std::atoi(e)!=0;}()};
    return value;
}
// Original five-bit rows, seven rows per glyph. No font asset dependency.
const unsigned char* glyph(char ch) {
    static const unsigned char digits[10][7]={
        {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},
        {30,1,1,14,1,1,30},{2,6,10,18,31,2,2},{31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},{14,17,17,15,1,1,14}};
    static const char letters[]="AEFGMNPRST.-";
    static const unsigned char rows[][7]={
        {14,17,17,31,17,17,17},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
        {14,17,16,23,17,17,14},{17,27,21,21,17,17,17},{17,25,21,19,17,17,17},
        {30,17,17,30,16,16,16},{30,17,17,30,20,18,17},{15,16,16,14,1,1,30},
        {31,4,4,4,4,4,4},{0,0,0,0,0,6,6},{0,0,0,31,0,0,0}};
    static const unsigned char blank[7]={0};
    if (ch>='0'&&ch<='9') return digits[ch-'0'];
    const char* found=std::strchr(letters,ch);
    if (found && ch) return rows[found-letters];
    static const char extra[]="BCDHIJKLOQUVWXYZ_>/:+";
    static const unsigned char extra_rows[][7]={
        {30,17,17,30,17,17,30},{14,17,16,16,16,17,14},{30,17,17,17,17,17,30},
        {17,17,17,31,17,17,17},{14,4,4,4,4,4,14},{7,2,2,2,2,18,12},
        {17,18,20,24,20,18,17},{16,16,16,16,16,16,31},{14,17,17,17,17,17,14},
        {14,17,17,17,21,18,13},{17,17,17,17,17,17,14},{17,17,17,17,17,10,4},
        {17,17,17,21,21,21,10},{17,17,10,4,10,17,17},{17,17,10,4,4,4,4},
        {31,1,2,4,8,16,31},{0,0,0,0,0,0,31},{16,8,4,2,4,8,16},
        {1,2,2,4,8,8,16},{0,6,6,0,6,6,0},{0,4,4,31,4,4,0}};
    if (ch>='a' && ch<='z') return font5x7[ch-' '];
    found=std::strchr(extra,ch);
    return found && ch ? extra_rows[found-extra] : blank;
}

struct Color { unsigned char red,green,blue; };
constexpr Color card{18,29,43}, border{78,101,121}, selected_row{39,59,78};
constexpr Color accent{255,199,102}, white{245,249,255}, muted{178,198,216};

struct Canvas {
    uint32_t* pixels;
    unsigned width;
    bool bgra;

    void fill(unsigned x,unsigned y,unsigned w,unsigned h,Color color) const {
        const uint32_t first=bgra?color.blue:color.red;
        const uint32_t third=bgra?color.red:color.blue;
        const uint32_t pixel=0xff000000u|(third<<16)|(uint32_t(color.green)<<8)|first;
        for (unsigned row=y;row<y+h;++row)
            std::fill_n(pixels+size_t(row)*width+x,w,pixel);
    }

    void text(unsigned x,unsigned y,const char* line,unsigned scale,Color color) const {
        for (;*line && x+5*scale<=width;++line,x+=6*scale) {
            const auto* rows=glyph(*line);
            for (unsigned row=0;row<7;++row)
                for (unsigned column=0;column<5;++column)
                    if (rows[row]&(16u>>column))
                        fill(x+column*scale,y+row*scale,scale,scale,color);
        }
    }
};

void draw_invite_picker(const Canvas& canvas,unsigned height,unsigned scale,const Picker& view) {
    const unsigned inset=10*scale;
    const unsigned content_width=canvas.width-2*inset;
    const unsigned footer=height/scale-26;
    constexpr unsigned list_top=44;
    const unsigned row_height=(footer-19-list_top)/visible_choices;
    canvas.fill(0,0,canvas.width,height,border);
    canvas.fill(1,1,canvas.width-2,height-2,card);
    canvas.fill(0,0,canvas.width,2*scale,accent);
    canvas.text(inset,8*scale,"INVITE FRIENDS",scale+scale/2,white);
    canvas.fill(inset,26*scale,content_width,scale,border);
    canvas.text(inset,33*scale,"ONLINE FRIENDS",scale,muted);
    if (view.multiple) {
        constexpr std::string_view navigation="D-PAD / ARROWS";
        canvas.text(canvas.width-inset-(navigation.size()*6-1)*scale,33*scale,navigation.data(),scale,muted);
    }

    const auto draw_row=[&](unsigned y,unsigned rows,const char* label,bool highlighted) {
        if (highlighted) {
            canvas.fill(inset,y*scale,content_width,rows*scale,selected_row);
            canvas.fill(inset,y*scale,2*scale,rows*scale,accent);
        }
        canvas.text(15*scale,(y+(rows-7)/2)*scale,label,scale,highlighted?white:muted);
    };
    if (!view.count) draw_row(list_top,row_height-1,"NO ONLINE FRIENDS",false);
    for (unsigned row=0;row<view.count;++row) {
        draw_row(list_top+row*row_height,row_height-1,view.choices[row].data(),
                 !view.manage_selected && row==view.selected);
    }
    if (view.can_manage) {
        canvas.fill(inset,(footer-18)*scale,content_width,scale,border);
        draw_row(footer-15,10,"MANAGE FRIENDS",view.manage_selected);
    }

    const auto* pad_help=view.manage_selected?"X OPEN    O BACK":view.count?"X INVITE  O BACK":"O BACK";
    const auto* keyboard_help=view.manage_selected?"Z OPEN    X BACK":view.count?"Z INVITE  X BACK":"X BACK";
    canvas.text(inset,footer*scale,"PLAYSTATION",scale,muted);
    canvas.text(94*scale,footer*scale,pad_help,scale,white);
    canvas.text(inset,(footer+11)*scale,"KEYBOARD",scale,muted);
    canvas.text(94*scale,(footer+11)*scale,keyboard_help,scale,white);
}

void draw_picker(const Canvas& canvas,unsigned height,unsigned scale,const Picker& view) {
    const unsigned inset=10*scale;
    const unsigned heading_scale=scale+scale/2;
    const bool rooms=view.kind==InvitePicker::rooms || view.kind==InvitePicker::searching_rooms;
    canvas.fill(0,0,canvas.width,height,border);
    canvas.fill(1,1,canvas.width-2,height-2,card);
    canvas.fill(0,0,canvas.width,2*scale,accent);
    const auto* heading=view.kind==InvitePicker::campaign_recovery?"CAMPAIGN PARTNER LEFT":
        rooms?"PUBLIC ROOMS":"ACCEPT INVITATION";
    canvas.text(inset,9*scale,heading,heading_scale,white);
    canvas.fill(inset,26*scale,canvas.width-2*inset,scale,border);

    const unsigned footer=height/scale-(rooms?40u:29u);
    constexpr unsigned list_top=44;
    const unsigned row_height=(footer-8-list_top)/visible_choices;
    if (view.multiple)
        canvas.text(inset,33*scale,"D-PAD / ARROWS TO CHOOSE",scale,muted);

    const unsigned rows=std::max(1u,view.count);
    for (unsigned row=0;row<rows;++row) {
        const unsigned y=(list_top+row*row_height)*scale;
        const bool highlighted=view.count && row==view.selected;
        if (highlighted) {
            canvas.fill(inset,y,canvas.width-2*inset,(row_height-1)*scale,selected_row);
            canvas.fill(inset,y,2*scale,(row_height-1)*scale,accent);
        }
        const auto* label="NO INVITATIONS";
        if (rooms) label=view.kind==InvitePicker::searching_rooms?"SEARCHING...":"NO PUBLIC ROOMS";
        if (view.count) label=view.choices[row].data();
        canvas.text(15*scale,y+(row_height-8)/2*scale,label,scale,highlighted?white:muted);
    }

    const auto* pad_help=view.count?"PLAYSTATION  X ACCEPT  O BACK":"PLAYSTATION  O BACK";
    const auto* keyboard_help=view.count?"KEYBOARD     Z ACCEPT  X BACK":"KEYBOARD     X BACK";
    if (rooms && view.count) {
        pad_help="PLAYSTATION  X JOIN  O BACK";
        keyboard_help="KEYBOARD     Z JOIN  X BACK";
    }
    canvas.fill(inset,(footer-5)*scale,canvas.width-2*inset,scale,border);
    canvas.text(inset,footer*scale,pad_help,scale,white);
    canvas.text(inset,(footer+11)*scale,keyboard_help,scale,muted);
    if (rooms) canvas.text(inset,(footer+22)*scale,"SQUARE / KEYBOARD A REFRESH",scale,muted);
}

void draw_friends(const Canvas& canvas,unsigned height,unsigned scale,const FriendsPanelView& view) {
    const unsigned inset=10*scale;
    const unsigned footer=height/scale-(view.editing?32u:21u);
    canvas.fill(0,0,canvas.width,height,border);
    canvas.fill(1,1,canvas.width-2,height-2,card);
    canvas.fill(0,0,canvas.width,2*scale,accent);
    canvas.text(inset,8*scale,"FRIENDS",scale+scale/2,white);
    canvas.text(inset,23*scale,view.account.c_str(),scale,white);
    constexpr std::string_view running="GAME CONTINUES";
    canvas.text(canvas.width-inset-(running.size()*6-1)*scale,23*scale,running.data(),scale,muted);
    canvas.text(inset,34*scale,view.endpoint.c_str(),scale,muted);
    constexpr std::string_view sections[]={"FRIENDS","RECEIVED REQUESTS","SENT REQUESTS","ADD FRIEND"};
    const auto section=static_cast<unsigned>(view.section);
    canvas.fill(inset,46*scale,canvas.width-2*inset,12*scale,selected_row);
    if (canvas.width>=TB_FRIENDS_PANEL_MAX_WIDTH*scale) {
        unsigned x=inset;
        for (unsigned i=0;i<std::size(sections);++i) {
            const auto tab_width=(sections[i].size()*6+4)*scale;
            canvas.text(x+2*scale,49*scale,sections[i].data(),scale,i==section?accent:muted);
            if (i==section) canvas.fill(x,57*scale,tab_width,scale,accent);
            x+=tab_width;
        }
    } else {
        canvas.text(13*scale,49*scale,sections[section].data(),scale,accent);
        canvas.text(canvas.width-inset-20*scale,49*scale,"L/R",scale,muted);
    }
    if (!view.status.empty()) {
        std::string_view remaining=view.status;
        const auto columns=(canvas.width/scale-26)/6;
        for (unsigned row=0;row<6 && !remaining.empty();++row) {
            auto count=std::min<size_t>(columns,remaining.size());
            if (count<remaining.size()) {
                const auto space=remaining.rfind(' ',count);
                if (space!=std::string_view::npos && space) count=space;
            }
            const auto line=std::string(remaining.substr(0,count));
            canvas.text(13*scale,(63+row*10)*scale,line.c_str(),scale,white);
            remaining.remove_prefix(count);
            while (!remaining.empty() && remaining.front()==' ') remaining.remove_prefix(1);
        }
    } else if (!view.connected) {
        canvas.text(13*scale,66*scale,view.connecting?"CONNECTING...":"NOT CONNECTED",scale,white);
        if (!view.connecting) canvas.text(13*scale,80*scale,"REOPEN ONLINE BATTLE TO RETRY",scale,muted);
    } else if (view.busy) {
        canvas.text(13*scale,66*scale,"WAITING FOR SERVER...",scale,white);
    } else if (view.section==FriendsSection::add) {
        canvas.text(13*scale,64*scale,"USERNAME",scale,muted);
        canvas.fill(13*scale,75*scale,canvas.width-26*scale,15*scale,selected_row);
        const auto username=view.username+(view.editing?"_":"");
        canvas.text(17*scale,79*scale,username.c_str(),scale,white);
        if (view.editing) {
            constexpr char keys[]="abcdefghijklmnopqrstuvwxyz0123456789_-";
            const unsigned column_width=(canvas.width/scale-26)/8;
            const unsigned row_height=(footer-97)/5;
            for (unsigned i=0;i<40;++i) {
                const auto x=(13+(i%8)*column_width)*scale,y=(95+(i/8)*row_height)*scale;
                if (i==view.keyboard_key) canvas.fill(x,y,(column_width-1)*scale,(row_height-1)*scale,accent);
                char text[2]={i<38?keys[i]:char(0),0};
                if (view.upper && text[0]>='a' && text[0]<='z') text[0]=char(text[0]-'a'+'A');
                const std::string_view label=i==38?"DEL":i==39?"DONE":text;
                const auto label_width=label.size()*6-1;
                canvas.text(x+(column_width-label_width)/2*scale,y+(row_height-7)/2*scale,
                            label.data(),scale,i==view.keyboard_key?card:white);
            }
        } else for (size_t i=0;i<view.actions.size() && i<2;++i) {
            const auto y=static_cast<unsigned>(95+i*12)*scale;
            if (i==view.action_selected) canvas.fill(13*scale,y,canvas.width-26*scale,11*scale,selected_row);
            canvas.text(17*scale,y+2*scale,view.actions[i].c_str(),scale,i==view.action_selected?accent:muted);
        }
    } else if (view.details) {
        if (!view.rows.empty()) canvas.text(13*scale,66*scale,view.rows[view.selected].c_str(),scale,white);
        if (view.confirm_remove) canvas.text(13*scale,78*scale,"REMOVE THIS FRIEND?",scale,white);
        for (size_t i=0;i<view.actions.size() && i<2;++i) {
            const auto y=static_cast<unsigned>(91+i*12)*scale;
            if (i==view.action_selected) canvas.fill(13*scale,y,canvas.width-26*scale,11*scale,selected_row);
            canvas.text(17*scale,y+2*scale,view.actions[i].c_str(),scale,i==view.action_selected?accent:muted);
        }
    } else {
        const auto selected=view.rows.empty()?0:std::min(view.selected,view.rows.size()-1);
        const auto rows_per_page=(footer-63)/12;
        const auto first=selected/rows_per_page*rows_per_page;
        const auto count=std::min<size_t>(view.rows.size()-first,rows_per_page);
        if (!count) canvas.text(13*scale,66*scale,view.section==FriendsSection::friends?"NO FRIENDS YET":"NO REQUESTS",scale,muted);
        for (size_t i=0;i<count;++i) {
            const auto y=static_cast<unsigned>(61+i*12)*scale;
            if (first+i==selected) {
                canvas.fill(10*scale,y,canvas.width-20*scale,11*scale,selected_row);
                canvas.fill(10*scale,y,2*scale,11*scale,accent);
            }
            canvas.text(15*scale,y+2*scale,view.rows[first+i].c_str(),scale,white);
        }
    }
    if (view.editing) {
        canvas.text(inset,footer*scale,view.message.empty()?"PS TRIANGLE CASE  SQUARE DELETE":view.message.c_str(),scale,muted);
        canvas.text(inset,(footer+11)*scale,"PS X TYPE  O CANCEL  START DONE",scale,white);
        canvas.text(inset,(footer+22)*scale,"KEYBOARD ENTER DONE  ESC CANCEL",scale,muted);
    } else {
        const auto* help=!view.status.empty()?"CONFIRM OR BACK TO CONTINUE":view.busy?"WAITING / BACK IS AVAILABLE":
                         view.message.empty()?"LEFT/RIGHT CATEGORY  UP/DOWN LIST":view.message.c_str();
        canvas.text(inset,footer*scale,help,scale,muted);
        canvas.text(inset,(footer+11)*scale,view.status.empty()?"PS X SELECT O BACK / KEYS Z X":"PS X OK O BACK / KEYS Z X",scale,white);
    }
}

void draw_toast(const Canvas& canvas,unsigned height,unsigned scale,const Toast& view,double remaining) {
    canvas.fill(0,0,canvas.width,height,border);
    canvas.fill(1,1,canvas.width-2,height-2,card);
    canvas.fill(0,0,3*scale,height,accent);
    canvas.text(12*scale,9*scale,view.heading.data(),view.invitation?scale+scale/2:scale,white);
    canvas.text(12*scale,28*scale,view.detail.data(),scale,muted);
    const auto remaining_width=static_cast<unsigned>((canvas.width-4*scale)*remaining);
    canvas.fill(3*scale,height-2*scale,remaining_width,scale,accent);
}
}

static void set_picker_locked(InvitePicker kind,std::span<const std::string> choices,size_t selected) {
    picker.kind=kind;
    selected=choices.empty()?0:std::min(selected,choices.size()-1);
    picker.multiple=choices.size()>1;
    picker.can_manage=kind==InvitePicker::friends && !choices.empty();
    picker.manage_selected=picker.can_manage && selected==choices.size()-1;
    if (picker.can_manage) {
        choices=choices.first(choices.size()-1);
        if (picker.manage_selected) selected=choices.empty()?0:choices.size()-1;
    }
    const auto first=selected/visible_choices*visible_choices;
    picker.count=static_cast<unsigned>(std::min<size_t>(choices.size()-first,visible_choices));
    picker.selected=static_cast<unsigned>(selected-first);
    for (unsigned row=0;row<picker.count;++row)
        std::snprintf(picker.choices[row].data(),picker.choices[row].size(),"%s",choices[first+row].c_str());
    if (!panel_active) { panel_pressed=0;panel_previous=UINT32_MAX; }
    panel_active=true;
}
void tb_panel_show(InvitePicker kind,std::span<const std::string> choices,size_t selected) {
    std::lock_guard guard(overlay_mutex);
    // Another native dialog takes ownership, including asynchronous room search.
    friends_view.reset();
    tb_friends_input_mode(0,0);
    set_picker_locked(kind,choices,selected);
}
void tb_panel_update(InvitePicker kind,std::span<const std::string> choices,size_t selected) {
    std::lock_guard guard(overlay_mutex);
    if (panel_active && picker.kind==kind) set_picker_locked(kind,choices,selected);
}
static void close_picker_locked() {
    if (panel_active || friends_view) panel_waits_for_release=panel_previous!=0;
    friends_view.reset();
    tb_friends_input_mode(0,0);
    panel_active=false; panel_pressed=panel_previous=0;
}
void tb_panel_close() {
    std::lock_guard guard(overlay_mutex);
    close_picker_locked();
}
bool tb_panel_visible(InvitePicker kind) {
    std::lock_guard guard(overlay_mutex);
    return panel_active && picker.kind==kind;
}
void tb_panel_close_if(InvitePicker kind) {
    std::lock_guard guard(overlay_mutex);
    if (panel_active && picker.kind==kind) close_picker_locked();
}
PanelPadInput tb_panel_input(uint32_t buttons) {
    std::lock_guard guard(overlay_mutex);
    if (!panel_active && !friends_view) {
        if (!buttons) panel_waits_for_release=false;
        return panel_waits_for_release?PanelPadInput::captured:PanelPadInput::passthrough;
    }
    const uint32_t pressed=buttons&~panel_previous;
    panel_pressed|=pressed;
    panel_previous=buttons;
    // Let the title unwind its search screen or empty inbox on the same Back
    // press that dismisses the panel, then suppress held input until release.
    const bool title_back=!friends_view && (picker.kind==InvitePicker::rooms || picker.kind==InvitePicker::searching_rooms ||
        (picker.kind==InvitePicker::invitations && !picker.count));
    if (title_back && (pressed&0x2000))
        return PanelPadInput::back;
    return PanelPadInput::captured;
}
uint32_t tb_panel_take_input() {
    std::lock_guard guard(overlay_mutex);
    const auto buttons=panel_pressed; panel_pressed=0; return buttons;
}
void tb_show_invite_toast(const char* sender) {
    std::lock_guard guard(overlay_mutex);
    Toast value;
    std::snprintf(value.heading.data(),value.heading.size(),"%s",sender);
    std::snprintf(value.detail.data(),value.detail.size(),"INVITED YOU");
    queue_toast(value);
}
bool tb_friends_panel_show(const FriendsPanelView& view,bool from_invite) {
    std::lock_guard guard(overlay_mutex);
    if (!friends_view && panel_active && !(from_invite && picker.kind==InvitePicker::friends)) return false;
    if (!friends_view) {panel_pressed=0;panel_previous=UINT32_MAX;}
    auto snapshot=std::make_shared<FriendsPanelView>(view);
    snapshot->selected=view.rows.empty()?0:std::min(view.selected,view.rows.size()-1);
    friends_view=std::move(snapshot);
    tb_friends_input_mode(1,view.editing);
    return true;
}
bool tb_friends_panel_visible() {std::lock_guard guard(overlay_mutex);return bool(friends_view);}
void tb_friends_panel_close() {
    std::lock_guard guard(overlay_mutex);
    if (!friends_view) return;
    friends_view.reset();
    tb_friends_input_mode(0,0);
    if (panel_active) {panel_pressed=0;panel_previous=UINT32_MAX;}
    else {panel_waits_for_release=panel_previous!=0;panel_pressed=panel_previous=0;}
}
bool tb_show_friends_hint() {
    std::lock_guard guard(overlay_mutex);
    advance_toast(Clock::now());
    if (toast.heading[0] || !queued_toasts.empty()) return false;
    std::snprintf(toast.heading.data(),toast.heading.size(),"FRIENDS");
    std::snprintf(toast.detail.data(),toast.detail.size(),"F2 / SELECT+TRIANGLE / VIEW+Y");
    toast.invitation=false;toast.friend_request=false;toast_until=Clock::now()+toast_duration;return true;
}
void tb_clear_invite_toast() {
    std::lock_guard guard(overlay_mutex);
    std::erase_if(queued_toasts,[](const auto& value){return value.invitation;});
    if (toast.invitation) toast={};
    advance_toast(Clock::now());
}
void tb_show_network_toast(const char* heading,const char* detail) {
    std::lock_guard guard(overlay_mutex);
    Toast value;value.invitation=false;
    std::snprintf(value.heading.data(),value.heading.size(),"%s",heading);
    std::snprintf(value.detail.data(),value.detail.size(),"%s",detail);
    queue_toast(value);
}
extern "C" void tb_render_scale_fallback() {
    tb_show_network_toast("RENDER SCALE UNAVAILABLE", "USING NATIVE RESOLUTION");
}
extern "C" void tb_antialiasing_toast(int on) {
    std::lock_guard guard(overlay_mutex);
    constexpr const char* heading = "ANTIALIASING";
    std::erase_if(queued_toasts, [](const auto& value) {
        return std::strcmp(value.heading.data(), "ANTIALIASING") == 0;
    });
    Toast value;
    value.invitation = false;
    std::snprintf(value.heading.data(), value.heading.size(), "%s", heading);
    std::snprintf(value.detail.data(), value.detail.size(), "FXAA %s", on ? "ON" : "OFF");
    if (std::strcmp(toast.heading.data(), heading) == 0) {
        toast = value;
        toast_until = Clock::now() + toast_duration;
    } else queue_toast(value);
}
void tb_show_friend_request_toast(const char* sender) {
    std::lock_guard guard(overlay_mutex);
    Toast value;value.invitation=false;value.friend_request=true;
    std::snprintf(value.heading.data(),value.heading.size(),"%s",sender);
    std::snprintf(value.detail.data(),value.detail.size(),"FRIEND REQUEST / F2 TO VIEW");
    queue_toast(value);
}
void tb_clear_friend_request_toasts() {
    std::lock_guard guard(overlay_mutex);
    std::erase_if(queued_toasts,[](const auto& value){return value.friend_request;});
    if (toast.friend_request) toast={};
    advance_toast(Clock::now());
}
bool tb_friend_request_toast_visible() {
    std::lock_guard guard(overlay_mutex);advance_toast(Clock::now());return toast.heading[0] && toast.friend_request;
}

extern "C" void tb_fps_guest_flip() {flips.fetch_add(1,std::memory_order_relaxed);tb_gameplay_event(0,0);}
extern "C" uint64_t tb_fps_guest_serial() {return flips.load(std::memory_order_relaxed);}
extern "C" void tb_fps_present() {presents.fetch_add(1,std::memory_order_relaxed);}
extern "C" void tb_fps_toggle() {auto& e=enabled();const bool on=!e.load(std::memory_order_relaxed);e.store(on,std::memory_order_relaxed);tb_settings_note_overlay(on);}
static int draw_overlay(void* pixels,uint32_t width,uint32_t height,int bgra,tb_overlay_region* region,bool notification)
{
    if (!pixels || !region) return 0;

    enum class Mode { fps, picker, invitation, friends };
    Mode mode=Mode::fps;
    Picker picker_view;
    Toast toast_view;
    std::shared_ptr<const FriendsPanelView> friends_panel;
    double remaining=0;
    {
        std::lock_guard guard(overlay_mutex);
        if (!notification && panel_active) {
            mode=Mode::picker;
            picker_view=picker;
        }
        if (!notification && friends_view) {mode=Mode::friends;friends_panel=friends_view;}
        if (notification && toast.heading[0]) {
            const auto now=Clock::now();
            advance_toast(now);
            if (now<toast_until) {
                toast_view=toast;
                remaining=std::chrono::duration<double>(toast_until-now)/toast_duration;
                mode=Mode::invitation;
            }
        }
    }
    if (notification && !toast_view.heading[0]) return 0;
    if (mode==Mode::fps && !enabled().load(std::memory_order_relaxed)) return 0;

    char rate[32]="--";
    if (mode==Mode::fps) {
        static FpsSample sample;
        const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
        sample.update(ns,flips.load(std::memory_order_relaxed),presents.load(std::memory_order_relaxed));
        if (sample.ready) std::snprintf(rate,sizeof rate,"%.0f",sample.game_fps);
    }

    const bool sending_invite=mode==Mode::picker && picker_view.kind==InvitePicker::friends;
    const bool large_panel=mode==Mode::friends || mode==Mode::picker;
    const bool editing=mode==Mode::friends && friends_panel->editing;
    unsigned card_width, card_height, margin;
    switch (mode) {
    case Mode::friends:
        card_width=friends_min_width;
        card_height=editing?friends_editor_min_height:friends_min_height;
        margin=0;
        break;
    case Mode::picker:
        card_width=friends_min_width;
        card_height=friends_min_height;
        margin=0;
        break;
    case Mode::invitation:
        card_width=toast_view.invitation?184:224; card_height=toast_height; margin=10;
        break;
    case Mode::fps:
        card_width=static_cast<unsigned>(std::strlen(rate))*6+5; card_height=13; margin=8;
        break;
    }
    const bool centered=mode==Mode::picker || mode==Mode::friends;
    const unsigned max_scale=mode==Mode::fps
        ? (height>=1400?3u:2u)
        : std::clamp((height+180)/360,2u,TB_OVERLAY_MAX_SCALE);
    const unsigned scale=std::min({max_scale,width/(card_width+2*margin),height/(card_height+2*margin)});
    if (!scale) return 0;

    if (large_panel) {
        constexpr unsigned screen_padding=8;
        card_width=std::clamp(width/scale-screen_padding,card_width,TB_FRIENDS_PANEL_MAX_WIDTH);
        const auto max_height=editing?TB_FRIENDS_PANEL_MAX_HEIGHT:friends_list_height;
        card_height=std::clamp(height/scale-screen_padding,card_height,max_height);
    }
    const unsigned draw_width=card_width*scale, draw_height=card_height*scale;
    const unsigned offset=mode==Mode::fps?margin:margin*scale;
    *region={centered?(width-draw_width)/2:offset,centered?(height-draw_height)/2:offset,draw_width,draw_height};
    if (mode==Mode::fps) region->x=width-draw_width-offset;
    const Canvas canvas{static_cast<uint32_t*>(pixels),draw_width,bgra!=0};
    if (mode==Mode::friends) {
        draw_friends(canvas,draw_height,scale,*friends_panel);
    } else if (sending_invite) {
        draw_invite_picker(canvas,draw_height,scale,picker_view);
    } else if (mode==Mode::picker) {
        draw_picker(canvas,draw_height,scale,picker_view);
    } else if (mode==Mode::invitation) {
        draw_toast(canvas,draw_height,scale,toast_view,remaining);
    } else {
        canvas.fill(0,0,draw_width,draw_height,{16,16,16});
        canvas.text(3*scale,3*scale,rate,scale,{240,240,240});
    }
    return 1;
}

extern "C" int tb_draw_overlay(void* pixels,uint32_t width,uint32_t height,int bgra,tb_overlay_region* region) {
    return draw_overlay(pixels,width,height,bgra,region,false);
}

extern "C" int tb_draw_notification_toast(void* pixels,uint32_t width,uint32_t height,int bgra,tb_overlay_region* region) {
    return draw_overlay(pixels,width,height,bgra,region,true);
}
