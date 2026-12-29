// V40: pre-rendered approved 800x480 design, with native LVGL data and hit targets.
// Included within the price_query anonymous namespace, all rendering under display lock.
enum class V40Page { Home, Voice, Transcript, Input, Searching, Success, Multi,
                     NotFound, Unclear, Timeout, Network, Chat };
constexpr size_t kV40FrameBytes = 800 * 480 * 2;
lv_obj_t* v40_root = nullptr;
lv_obj_t* v40_background = nullptr;
lv_obj_t* v40_clock = nullptr;
lv_obj_t* v40_digit[6] = {};
lv_obj_t* v40_dot[6] = {};
lv_obj_t* v40_focus = nullptr;
lv_obj_t* v40_wave[20] = {};
lv_obj_t* v40_promo_label = nullptr;  // V42 scrolling promo text
int v40_promo_offset = 0;
int v40_promo_period = 0;
uint8_t* v40_frame = nullptr;
// V43: pre-decoded result-page frames (Multi, Success). The result
// renders on the first TTS audio packet; tinfl-decoding 800x480
// then competed with opus decode/playback and stuttered the answer.
uint8_t* v40_cache[2] = {};  // [0]=Multi [1]=Success
tinfl_decompressor* v40_decoder = nullptr;
lv_img_dsc_t v40_descriptor = {};
V40Page v40_page = V40Page::Home;
int v40_decoded = -1;
std::string v40_digits, v40_stt, v40_reply;
std::vector<Item> v40_items;
size_t v40_selected = 0, v40_list_page = 0;
bool v40_from_multi = false;
bool v40_accept_voice = true;
bool v40_voice_had_stt = false;
bool v40_network = false;
uint32_t v40_deadline = 0;
uint32_t v40_tick = 0;
lv_timer_t* v40_hold = nullptr;

void V40Render(V40Page page);
void V40ResultLocked(const QueryResult& r);
void V40StartVoice();
void V40Home();
void V40Input();

lv_obj_t* V40Box(int x, int y, int w, int h, uint32_t color, int radius = 0) {
    auto* o = lv_obj_create(v40_root);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o,x,y); lv_obj_set_size(o,w,h);
    lv_obj_set_style_bg_color(o,lv_color_hex(color),0);
    lv_obj_set_style_bg_opa(o,LV_OPA_COVER,0);
    lv_obj_set_style_radius(o,radius,0);
    lv_obj_clear_flag(o,static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE));
    return o;
}

// V41: dynamic text must use the theme font (common charset, 6845
// glyphs, loaded from the assets partition), not the 926-glyph basic
// font V40 pointed at -- that ate most Chinese characters on device.
// Fallback chain: theme common -> supplement (price_db rare chars)
// -> server-pushed glyph cache / basic.
lv_font_t v41_text_font = {};
lv_font_t v41_supplement_font = {};
const lv_font_t* V41TextFont() {
    const lv_font_t* base = &BUILTIN_TEXT_FONT;
    if (auto* display = Board::GetInstance().GetDisplay()) {
        if (auto* theme = display->GetTheme()) {
            if (auto tf = theme->GetTextFont(); tf && tf->font()) base = tf->font();
        }
    }
    v41_supplement_font = xiaoyi_supplement_30;
    v41_supplement_font.fallback = base->fallback ? base->fallback : &BUILTIN_TEXT_FONT;
    v41_text_font = *base;
    v41_text_font.fallback = &v41_supplement_font;
    return &v41_text_font;
}
size_t V41Utf8Count(const std::string& s) {
    size_t n=0;
    for (unsigned char c : s) if ((c & 0xC0) != 0x80) n++;
    return n;
}

lv_obj_t* V40Label(const std::string& text, int x, int y, int w, int h,
                   uint32_t color=0x24374e, int scale=256,
                   bool bold=false, lv_text_align_t align=LV_TEXT_ALIGN_LEFT,
                   bool wrap=false) {
    auto* o = lv_label_create(v40_root);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o,x,y);
    lv_obj_set_size(o,w*256/scale,h*256/scale);
    lv_label_set_long_mode(o,wrap?LV_LABEL_LONG_WRAP:LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(o,bold?&xiaoyi_bold_45:V41TextFont(),0);
    lv_obj_set_style_text_color(o,lv_color_hex(color),0);
    lv_obj_set_style_text_align(o,align,0);
    lv_obj_set_style_transform_pivot_x(o,0,0);
    lv_obj_set_style_transform_pivot_y(o,0,0);
    lv_obj_set_style_transform_scale(o,scale,0);
    lv_label_set_text(o,text.c_str());
    lv_obj_clear_flag(o,static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE));
    return o;
}
enum class V40Action { Home, Voice, Input, EndVoice, Lookup, Clear, Backspace,
                      Prev, Next, ReturnList, ChatTalk, ExitChat, Face, Digit, Product };
void V40Hit(int x,int y,int w,int h,V40Action action,int value=0) {
    auto* hit=lv_obj_create(v40_root);
    lv_obj_remove_style_all(hit);
    lv_obj_set_pos(hit,x,y); lv_obj_set_size(hit,w,h);
    lv_obj_clear_flag(hit,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(hit,LV_OBJ_FLAG_CLICKABLE);
    uintptr_t arg=(static_cast<uintptr_t>(action)<<8)|static_cast<unsigned>(value);
    lv_obj_add_event_cb(hit,[](lv_event_t* e) {
        const auto n=reinterpret_cast<uintptr_t>(lv_event_get_user_data(e));
        const auto a=static_cast<V40Action>(n>>8);
        const int value=n&255;
        auto code=lv_event_get_code(e);
        if (a==V40Action::Face) {
            if (code==LV_EVENT_PRESSED) {
                if (v40_hold) lv_timer_delete(v40_hold);
                v40_hold=lv_timer_create([](lv_timer_t* t){
                    v40_hold=nullptr;
                    lv_timer_delete(t);
                    OpenPinPanel();
                },3000,nullptr);
            } else if (code==LV_EVENT_RELEASED || code==LV_EVENT_PRESS_LOST) {
                if(v40_hold) { lv_timer_delete(v40_hold); v40_hold=nullptr; }
            } else if (code==LV_EVENT_CLICKED && g_admin_full && !g_admin_active) {
                Application::GetInstance().ToggleChatState();
            }
            return;
        }
        if (code!=LV_EVENT_CLICKED || g_admin_active) return;
        switch(a) {
            case V40Action::Home: if(g_admin_full) ExitFullMode(); else V40Home(); break;
            case V40Action::Voice: V40StartVoice(); break;
            case V40Action::Input: V40Input(); break;
            case V40Action::EndVoice:
                Application::GetInstance().StopListening();
                // The final STT may arrive only after SendStopListening; allow it.
                v40_deadline=lv_tick_get()+6000;
                break;
            case V40Action::Lookup:
                if(!v40_stt.empty()) {
                    v40_accept_voice=false;
                    V40ResultLocked(QueryStructured(v40_stt));
                }
                break;
            case V40Action::Clear: v40_digits.clear(); break;
            case V40Action::Backspace: if(!v40_digits.empty()) v40_digits.pop_back(); break;
            case V40Action::Digit: if(v40_digits.size()<6) v40_digits+=char('0'+value); break;
            case V40Action::Prev: if(v40_list_page) --v40_list_page; V40Render(V40Page::Multi); break;
            case V40Action::Next:
                if((v40_list_page+1)*3<v40_items.size()) ++v40_list_page;
                V40Render(V40Page::Multi); break;
            case V40Action::Product:
                if(static_cast<size_t>(value)<v40_items.size()) {
                    v40_selected=value; v40_from_multi=true; V40Render(V40Page::Success);
                } break;
            case V40Action::ReturnList: V40Render(V40Page::Multi); break;
            case V40Action::ChatTalk: {
                auto& app=Application::GetInstance();
                if(app.GetDeviceState()==kDeviceStateSpeaking) app.StartListening();
                else if(app.GetDeviceState()!=kDeviceStateListening &&
                        app.GetDeviceState()!=kDeviceStateConnecting) app.ToggleChatState();
                break;
            }
            case V40Action::ExitChat: ExitFullMode(); break;
            default: break;
        }
        if (v40_page==V40Page::Input &&
            (a==V40Action::Clear || a==V40Action::Backspace || a==V40Action::Digit)) {
            for (size_t i=0;i<6;i++) {
                char s[2]={i<v40_digits.size()?v40_digits[i]:' ',0};
                if(v40_digit[i]) lv_label_set_text(v40_digit[i],s);
                if(v40_dot[i]) {
                    if(i<v40_digits.size()) lv_obj_add_flag(v40_dot[i],LV_OBJ_FLAG_HIDDEN);
                    else lv_obj_clear_flag(v40_dot[i],LV_OBJ_FLAG_HIDDEN);
                }
            }
            if(v40_focus && v40_digits.size()<6) lv_obj_set_x(v40_focus,34+58*v40_digits.size());
            if(v40_digits.size()==6) {
                v40_accept_voice=false;
                V40ResultLocked(QueryStructured(v40_digits));
            }
        }
    },LV_EVENT_ALL,reinterpret_cast<void*>(arg));
}

void V40Button(int x,int y,int w,int h,const char* label,V40Action a,bool primary=false,
               bool enabled=true) {
    auto* box=V40Box(x,y,w,h,!enabled?0xe8eff7:primary?0x267cf4:0xffffff,18);
    if(!primary) {
        lv_obj_set_style_border_width(box,2,0);
        lv_obj_set_style_border_color(box,lv_color_hex(0xa9c2e4),0);
        lv_obj_set_style_shadow_width(box,0,0);  // V43: no blur shadow (TTS load)
    }
    // Bold45 line height 66 at scale 200 -> 52px visual line; centre
    // that in the button (V40 used 35 and text sat low).
    V40Label(label,x,y+(h-52)/2,w,52,
             !enabled?0x9db2c8:primary?0xffffff:0x2674d9,200,true,LV_TEXT_ALIGN_CENTER);
    if(enabled) V40Hit(x,y,w,h,a);
}

void V40AbandonVoice() {
    v40_accept_voice=false;
    auto& app=Application::GetInstance();
    if(app.GetDeviceState()==kDeviceStateListening) app.StopListening();
}
void V40Home() {
    V40AbandonVoice();
    V40Render(V40Page::Home);
}
void V40Input() {
    V40AbandonVoice();
    v40_digits.clear();
    V40Render(V40Page::Input);
}
void V40StartVoice() {
    v40_accept_voice=true;
    v40_voice_had_stt=false;
    v40_stt.clear();
    V40Render(V40Page::Voice);
    auto& app=Application::GetInstance();
    if(app.GetDeviceState()==kDeviceStateSpeaking) app.StartListening();
    else if(app.GetDeviceState()!=kDeviceStateListening &&
            app.GetDeviceState()!=kDeviceStateConnecting) app.ToggleChatState();
}

bool V40DecodeInto(V40Page page, uint8_t* frame) {
    int i=static_cast<int>(page);
    if(!frame || !v40_decoder) return false;
    const auto& a=kV40Art[i];
    size_t in=a.size,out=kV40FrameBytes;
    tinfl_init(v40_decoder);
    const auto status=tinfl_decompress(v40_decoder,a.data,&in,frame,frame,&out,
                        TINFL_FLAG_PARSE_ZLIB_HEADER|TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if(status!=TINFL_STATUS_DONE || out!=kV40FrameBytes || in!=a.size) {
        ESP_LOGE(TAG,"V40 art decode failed: %d %d",i,status); return false;
    }
    if(a.delta) {
        auto* p=reinterpret_cast<uint16_t*>(frame);
        for(size_t n=800;n<800*480;n++) p[n]=static_cast<uint16_t>(p[n]+p[n-800]);
    }
    return true;
}
bool V40Decode(V40Page page) {
    int i=static_cast<int>(page);
    if(i==v40_decoded) return true;
    uint8_t* frame=v40_frame;
    if(page==V40Page::Multi && v40_cache[0]) frame=v40_cache[0];
    else if(page==V40Page::Success && v40_cache[1]) frame=v40_cache[1];
    else if(!V40DecodeInto(page,frame)) { v40_decoded=-1; return false; }
    v40_descriptor.header.magic=LV_IMAGE_HEADER_MAGIC;
    v40_descriptor.header.cf=LV_COLOR_FORMAT_RGB565;
    v40_descriptor.header.w=800; v40_descriptor.header.h=480;
    v40_descriptor.header.stride=1600;
    v40_descriptor.data_size=kV40FrameBytes;
    v40_descriptor.data=frame;
    v40_decoded=i;
    return true;
}

void V40UpdateClock() {
    if(!v40_clock) return;
    time_t t=time(nullptr); struct tm tmv={};
    localtime_r(&t,&tmv);
    char buf[48];
    static const char* kWeek[] = {"日","一","二","三","四","五","六"};
    if(tmv.tm_year+1900<2024) strcpy(buf,"--");
    else snprintf(buf,sizeof(buf),"%d年%d月%d日 %02d:%02d 星期%s",
                  tmv.tm_year+1900,tmv.tm_mon+1,tmv.tm_mday,
                  tmv.tm_hour,tmv.tm_min,kWeek[tmv.tm_wday%7]);
    if(strcmp(lv_label_get_text(v40_clock),buf)!=0) lv_label_set_text(v40_clock,buf);
}

void V40Render(V40Page page) {
    if(!v40_root) return;
    if(v40_hold) {lv_timer_delete(v40_hold);v40_hold=nullptr;}
    v40_page=page; v40_clock=nullptr; v40_background=nullptr;
    v40_promo_label=nullptr; g_promo_label=nullptr; v40_promo_offset=0;
    for(auto& p:v40_digit) p=nullptr;
    for(auto& p:v40_dot) p=nullptr;
    v40_focus=nullptr;
    for(auto& p:v40_wave) p=nullptr;
    lv_obj_clean(v40_root);
    v40_deadline=0;
    const bool art=V40Decode(page);
    if(art) {
        v40_background=lv_image_create(v40_root);
        lv_image_set_src(v40_background,&v40_descriptor);
        lv_obj_set_pos(v40_background,0,0);
        lv_obj_clear_flag(v40_background,static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE));
    }
    if(!art) {
        // A memory failure must not present an invisible actionable screen.
        V40Label("查价界面资源加载失败",30,28,740,60,0x24374e);
        V40Button(32,110,360,70,"返回首页",V40Action::Home);
        if(page==V40Page::Home) {
            V40Button(32,200,360,70,"语音查询",V40Action::Voice,true);
            V40Button(32,290,360,70,"手动查价",V40Action::Input);
            return;
        }
        if(page==V40Page::Input) {
            for(int i=0;i<12;i++) {
                const char* key[]={"1","2","3","4","5","6","7","8","9","清除","0","退格"};
                int x=400+i%3*126,y=82+i/3*92;
                V40Box(x,y,117,83,0xffffff,16);
                V40Label(key[i],x,y+20,117,55,0x24374e,220,true,LV_TEXT_ALIGN_CENTER);
            }
        } else if(page!=V40Page::Success && page!=V40Page::Multi) return;
    }
    if(page!=V40Page::Home) V40Hit(22,15,120,60,V40Action::Home);
    switch(page) {
        case V40Page::Home: {
            // V44: 店主's new home image baked as art (big 查价格
            // title, wake hint, both buttons, Xiaoyang). No version
            // label here (admin page carries it). Date/time and the
            // promo label + scrolling text are dynamic (V45).
            v40_clock=V40Label("",40,14,430,44,0x183460,155,true);
            V40UpdateClock();
            // Hit targets match the baked buttons in the new art:
            // voice x35-383 y238-302, input x35-383 y313-377.
            V40Hit(35,238,348,64,V40Action::Voice);
            V40Hit(35,313,348,64,V40Action::Input);
            // V47 promo: ONE baked pill x13-787 y408-464, centre
            // (400,436). 店主 (V46 device photo): scrolling text
            // sits visibly HIGHER than the 门店精选 label. Root
            // cause: same object-top y416 is NOT same visual line
            // across fonts. LVGL glyph top = y + (line_height -
            // base_line - box_h - ofs_y) * scale.
            // Label bold45 (line66 base13, glyph union box_h45
            // ofs_y-5, scale160): ink y416+8.1 .. 416+36.3,
            // visual centre 438.2.
            // Scroll regular30 (line43 base13, typical CJK box_h29
            // ofs_y-3, scale240): ink y416+3.8 .. 416+30.9,
            // visual centre 433.3 -- ~5px higher, as 店主 saw.
            // V47: label up 2 (y414, centre 436.2), scroll clip
            // down 3 (y419, centre 436.3): visual centres aligned
            // on the pill centre 436, ink tops/bottoms aligned too.
            // Label left-aligned x78 w128 + LONG_CLIP (V46 fix for
            // "门店..." truncation). Scroll window x213-760 fills
            // the rest of the pill; scroll pauses while speaking.
            {
                auto* lab=V40Label("门店精选",78,414,128,40,0xe8640c,160,true);
                lv_label_set_long_mode(lab,LV_LABEL_LONG_CLIP);
            }
            {
                auto* clip=lv_obj_create(v40_root);
                lv_obj_remove_style_all(clip);
                lv_obj_set_pos(clip,213,419); lv_obj_set_size(clip,547,40);
                lv_obj_set_style_bg_opa(clip,LV_OPA_TRANSP,0);
                lv_obj_set_style_pad_all(clip,0,0);
                lv_obj_set_style_clip_corner(clip,true,0);
                lv_obj_clear_flag(clip,static_cast<lv_obj_flag_t>(
                    LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE));
                const std::string promo="欢迎光临易站便利店 · 今日促销请见店内海报";
                auto* lbl=lv_label_create(clip);
                lv_obj_remove_style_all(lbl);
                lv_label_set_long_mode(lbl,LV_LABEL_LONG_CLIP);
                lv_obj_set_style_text_font(lbl,V41TextFont(),0);
                lv_obj_set_style_text_color(lbl,lv_color_hex(0x3c5069),0);
                lv_obj_set_style_transform_pivot_x(lbl,0,0);
                lv_obj_set_style_transform_pivot_y(lbl,0,0);
                lv_obj_set_style_transform_scale(lbl,240,0);
                lv_label_set_text(lbl,(promo+"        ").c_str());
                lv_obj_update_layout(lbl);
                v40_promo_period=lv_obj_get_width(lbl)*240/256;
                lv_label_set_text(lbl,(promo+"        "+promo+"        ").c_str());
                lv_obj_set_size(lbl,2600,43);
                lv_obj_set_pos(lbl,0,0);
                lv_obj_clear_flag(lbl,static_cast<lv_obj_flag_t>(
                    LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE));
                v40_promo_label=lbl;
                g_promo_label=lbl;
            }
            // Long-press Xiaoyang's face (centre ~595,175) -> admin.
            V40Hit(500,40,230,240,V40Action::Face);
            break;
        }
        case V40Page::Voice:
            for(int i=0;i<20;i++) {
                static const int kWave[10]={16,30,48,66,84,62,44,30,20,14};
                int h=kWave[i<10?i:19-i];
                int x=i<10?132+i*13:538+(i-10)*13;
                v40_wave[i]=V40Box(x,197-h/2,6,h, i<10?0x82b2ff:0xc696f3,3);
            }
            V40Button(302,418,196,48,"结束聆听",V40Action::EndVoice);
            break;
        case V40Page::Transcript:
            V40Label(v40_stt,60,255,680,88,0x24374e,340,false,LV_TEXT_ALIGN_CENTER,true);
            V40Button(190,386,200,62,"重新说",V40Action::Voice);
            V40Button(410,386,200,62,"查价",V40Action::Lookup,true);
            break;
        case V40Page::Input:
            v40_focus=V40Box(34+58*v40_digits.size(),345,51,64,0xffffff,10);
            lv_obj_set_style_bg_opa(v40_focus,LV_OPA_TRANSP,0);
            lv_obj_set_style_border_width(v40_focus,2,0);
            lv_obj_set_style_border_color(v40_focus,lv_color_hex(0x377def),0);
            for(int i=0;i<6;i++) {
                char s[2]={static_cast<size_t>(i)<v40_digits.size()?v40_digits[i]:' ',0};
                // V42: digit glyph optical centre dead centre of the
                // 51x64 slot (centre y=377). Bold45 digits: box_h
                // 33-35, baseline at label_y+53, so label y=340 puts
                // the glyph box at 359..394 (centre 376.5); V41 used
                // y=347 and digits sat ~7px low on device. Horizontal:
                // glyph box centre = slot centre 59.5+i*58 (ofs_x and
                // box_w per digit cancel). Dot centre y=377 too.
                v40_digit[i]=V40Label(s,34+i*58+12,340,27,66,0x2674d9,256,true,LV_TEXT_ALIGN_CENTER);
                v40_dot[i]=V40Box(34+i*58+20,372,10,10,0x9db2c8,5);
                if(static_cast<size_t>(i)<v40_digits.size())
                    lv_obj_add_flag(v40_dot[i],LV_OBJ_FLAG_HIDDEN);
            }
            for(int i=0;i<12;i++) {
                auto a=i<9?V40Action::Digit:i==9?V40Action::Clear:
                           i==10?V40Action::Digit:V40Action::Backspace;
                V40Hit(400+i%3*126,82+i/3*92,117,83,a,i<9?i+1:0);
            }
            break;
        case V40Page::Searching:
            {
                int pw=static_cast<int>(V41Utf8Count(v40_stt))*26+56;
                if(pw<180) pw=180;
                if(pw>560) pw=560;
                auto* pill=V40Box(400-pw/2,348,pw,52,0xffffff,26);
                lv_obj_set_style_border_width(pill,2,0);
                lv_obj_set_style_border_color(pill,lv_color_hex(0xa9c2e4),0);
                V40Label(v40_stt,400-pw/2+12,356,pw-24,40,0x526985,200,false,LV_TEXT_ALIGN_CENTER);
            }
            break;
        case V40Page::Success:
            if(v40_selected<v40_items.size()) {
                const auto& item=v40_items[v40_selected];
                const auto name=DisplayName(item.name);
                size_t nch=V41Utf8Count(name);
                int nscale=nch<=14?275:nch<=24?230:200;
                V40Label(name,272,140,474,96,0x25364c,nscale,false,LV_TEXT_ALIGN_LEFT,true);
                V40Label(FormatPrice(item.price_fen),272,218,465,150,0x25364c,560,true);
            }
            V40Hit(33,388,359,64,V40Action::Home);
            V40Label(v40_from_multi?"返回列表":"手动查价",406,394,361,52,0x2674d9,200,true,LV_TEXT_ALIGN_CENTER);
            V40Hit(406,388,361,64,v40_from_multi?V40Action::ReturnList:V40Action::Input);
            v40_deadline=lv_tick_get()+12000;
            break;
        case V40Page::Multi: {
            V40Label("找到 "+std::to_string(v40_items.size())+" 件匹配商品",34,79,560,57,0x24374e,230,true);
            for(size_t i=0;i<3 && v40_list_page*3+i<v40_items.size();i++) {
                size_t j=v40_list_page*3+i;
                const auto& item=v40_items[j];
                int y=139+93*i;
                auto* row=V40Box(33,y,734,83,0xffffff,18);
                lv_obj_set_style_border_width(row,2,0);
                lv_obj_set_style_border_color(row,lv_color_hex(0xa9c2e4),0);
                lv_obj_set_style_shadow_width(row,0,0);  // V43: no blur
                V40Box(49,y+17,48,48,0xe9f2ff,14);
                V40Label(std::to_string(j+1),49,y+20,48,46,0x357bf3,210,true,LV_TEXT_ALIGN_CENTER);
                V40Label(DisplayName(item.name),112,y+9,444,44,0x24374e,240,false);
                const auto tail=item.barcode.substr(item.barcode.size()>6?item.barcode.size()-6:0);
                V40Label("后6位 "+tail,112,y+50,440,30,0x697e98,170);
                V40Label(FormatPrice(item.price_fen),553,y+23,167,52,0x2477e9,230,true,LV_TEXT_ALIGN_RIGHT);
                V40Label(">",732,y+24,26,48,0xa8bdd4,200,true,LV_TEXT_ALIGN_CENTER);
                V40Hit(33,y,734,83,V40Action::Product,j);
            }
            V40Button(230,418,130,45,"上一页",V40Action::Prev,false,v40_list_page>0);
            V40Label(std::to_string(v40_list_page+1)+" / "+std::to_string((v40_items.size()+2)/3),
                        360,424,80,35,0x526985,170,false,LV_TEXT_ALIGN_CENTER);
            V40Button(440,418,130,45,"下一页",V40Action::Next,false,
                      (v40_list_page+1)*3<v40_items.size());
            v40_deadline=lv_tick_get()+30000;
            break;
        }
        case V40Page::NotFound:
            V40Hit(336,259,430,65,V40Action::Input); V40Hit(336,332,430,65,V40Action::Voice);
            v40_deadline=lv_tick_get()+15000; break;
        case V40Page::Unclear:
            V40Hit(336,259,430,65,V40Action::Voice); V40Hit(336,332,430,65,V40Action::Input);
            v40_deadline=lv_tick_get()+15000; break;
        case V40Page::Timeout:
            V40Hit(336,259,430,65,V40Action::Voice); V40Hit(336,332,430,65,V40Action::Home);
            v40_deadline=lv_tick_get()+15000; break;
        case V40Page::Network:
            V40Hit(336,259,430,65,V40Action::Input); V40Hit(336,332,430,65,V40Action::Voice);
            break;
        case V40Page::Chat:
            V40Box(305,92,445,76,0x266ce5,19);
            {
                const auto& q=v40_stt.empty()?std::string("请说话"):v40_stt;
                int qs=V41Utf8Count(q)<=18?205:175;
                V40Label(q,320,100,415,64,0xffffff,qs,false,LV_TEXT_ALIGN_LEFT,true);
            }
            {
                auto* bubble=V40Box(292,182,475,190,0xffffff,19);
                lv_obj_set_style_border_width(bubble,2,0);
                lv_obj_set_style_border_color(bubble,lv_color_hex(0xa9c2e4),0);
                lv_obj_set_style_shadow_width(bubble,0,0);  // V43: no blur
                const auto& r=v40_reply.empty()?std::string("随时为你服务。"):v40_reply;
                size_t rn=V41Utf8Count(r);
                // Lyrics arrive sentence by sentence: shrink to fit the
                // whole sentence in the bubble instead of clipping it.
                int rs=rn<=36?205:rn<=72?180:rn<=120?160:140;
                V40Label(r,311,194,437,168,0x25364c,rs,false,LV_TEXT_ALIGN_LEFT,true);
            }
            V40Hit(293,387,232,65,V40Action::ChatTalk);
            V40Hit(535,387,232,65,V40Action::ExitChat);
            V40Hit(35,85,250,330,V40Action::Face);
            break;
    }
}

void V40ResultLocked(const QueryResult& r) {
    v40_items=r.items; v40_selected=0; v40_list_page=0; v40_from_multi=false;
    V40Render(r.items.empty()?V40Page::NotFound:r.items.size()==1?V40Page::Success:V40Page::Multi);
}

void V40ShowCards(const QueryResult& r,bool expect_tts) {
    auto* display=Board::GetInstance().GetDisplay();
    if(!display || !v40_root || g_admin_active || g_admin_full) return;
    DisplayLockGuard lock(display);
    if(expect_tts && !v40_accept_voice) return;
    V40ResultLocked(r);
}

void V40SetFullMode(bool full) {
    if(!v40_root) return;
    v40_stt.clear(); v40_reply.clear();
    v40_accept_voice=!full;
    V40Render(full?V40Page::Chat:V40Page::Home);
}

void V40Init() {
    auto* display=Board::GetInstance().GetDisplay();
    if(!display) return;
    DisplayLockGuard lock(display);
    v40_frame=static_cast<uint8_t*>(heap_caps_malloc(kV40FrameBytes,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    v40_decoder=static_cast<tinfl_decompressor*>(heap_caps_malloc(sizeof(tinfl_decompressor),
                                              MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    // V43: pre-decode result pages now (boot), not on first TTS audio.
    for(int i=0;i<2;i++) {
        v40_cache[i]=static_cast<uint8_t*>(
            heap_caps_malloc(kV40FrameBytes,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
        if(v40_cache[i] && !V40DecodeInto(i==0?V40Page::Multi:V40Page::Success,
                                          v40_cache[i])) {
            heap_caps_free(v40_cache[i]); v40_cache[i]=nullptr;
        }
    }
    v40_root=lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(v40_root);
    lv_obj_set_size(v40_root,800,480); lv_obj_set_pos(v40_root,0,0);
    lv_obj_set_style_bg_color(v40_root,lv_color_hex(0xeef5ff),0);
    lv_obj_set_style_bg_opa(v40_root,LV_OPA_COVER,0);
    lv_obj_clear_flag(v40_root,LV_OBJ_FLAG_SCROLLABLE);
    V40Render(V40Page::Home);
    lv_obj_add_flag(v40_root,LV_OBJ_FLAG_HIDDEN);
    lv_timer_create([](lv_timer_t*) {
        if(g_admin_active) return;
        if(v40_deadline && static_cast<int32_t>(lv_tick_get()-v40_deadline)>=0) {
            if(v40_page==V40Page::Searching || v40_page==V40Page::Transcript ||
               v40_page==V40Page::Voice) {
                v40_accept_voice=false;
                V40Render(v40_voice_had_stt?V40Page::NotFound:V40Page::Unclear);
            } else V40Home();
            return;
        }
        if(v40_page==V40Page::Home && (++v40_tick%5)==0) V40UpdateClock();
        if(v40_page==V40Page::Voice &&
           !v40_voice_had_stt &&
           Application::GetInstance().GetDeviceState()!=kDeviceStateSpeaking) {
            // V43: freeze the wave once STT lands / TTS starts --
            // 20 box resizes every 200ms invalidated a strip over
            // the art while the answer was decoding/playing.
            bool active=Application::GetInstance().IsVoiceDetected();
            ++v40_tick;
            static const int kWave[10]={16,30,48,66,84,62,44,30,20,14};
            for(int i=0;i<20;i++) {
                int base=kWave[i<10?i:19-i];
                int h=active?base+((i*17+v40_tick*13)%36)
                            :base+static_cast<int>((v40_tick+i)%5)-2;
                if(v40_wave[i]) {lv_obj_set_height(v40_wave[i],h);lv_obj_set_y(v40_wave[i],197-h/2);}
            }
        }
    },200,nullptr);
    // V43 promo marquee stepper: 4px/100ms = 40px/s (half the
    // wakeups of V42's 50ms), home page only, paused while speaking
    // so it never competes with TTS (v34 lesson).
    lv_timer_create([](lv_timer_t*) {
        if(v40_page!=V40Page::Home || !v40_promo_label ||
           !g_promo_scrolling || v40_promo_period<=0) return;
        if(Application::GetInstance().GetDeviceState()==kDeviceStateSpeaking)
            return;
        v40_promo_offset-=4;
        if(v40_promo_offset<=-v40_promo_period)
            v40_promo_offset+=v40_promo_period;
        lv_obj_set_x(v40_promo_label,v40_promo_offset);
    },100,nullptr);
}

void V40Stt(const std::string& text) {
    auto* display=Board::GetInstance().GetDisplay();
    if(!display || !v40_root || g_admin_active) return;
    DisplayLockGuard lock(display);
    if(g_admin_full) {
        v40_stt=text; v40_reply.clear(); V40Render(V40Page::Chat); return;
    }
    if(!v40_accept_voice || v40_page==V40Page::Input) return;
    // V42: strip wake prefix + punctuation. Wake word alone cleans
    // to empty: stay on the listening page, do not search for it.
    std::string cleaned=CleanVoiceQuery(text);
    if(cleaned.empty()) {
        v40_voice_had_stt=false;
        if(v40_page!=V40Page::Voice) V40Render(V40Page::Voice);
        return;
    }
    v40_voice_had_stt=true; v40_stt=cleaned;
    V40Render(V40Page::Transcript);
}
