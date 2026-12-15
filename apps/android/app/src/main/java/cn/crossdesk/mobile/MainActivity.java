package cn.crossdesk.mobile;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.content.ClipData;
import android.content.Intent;
import android.content.ClipboardManager;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.InsetDrawable;
import android.hardware.input.InputManager;
import android.os.Build;
import android.os.Bundle;
import android.text.*;
import android.text.method.PasswordTransformationMethod;
import android.view.*;
import android.view.inputmethod.InputMethodManager;
import android.widget.*;
import org.json.JSONArray;
import org.json.JSONObject;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Set;

import static cn.crossdesk.mobile.MobileUi.*;

public final class MainActivity extends Activity implements NativeSession.Listener {
    private MobileUi ui;
    private PageHost pageHost;
    private AboutPages aboutPages;
    private AppUpdateChecker appUpdates;
    private View settingsUpdateDot, aboutUpdateDot, settingsUpdateButton, aboutUpdateRow;
    private TextView aboutUpdateLabel;
    private boolean navigatingBack;
    private FrameLayout canvas, safeArea;
    private LinearLayout root;
    private EditText remote;
    private TextView status, signalBadge, identitySummary;
    private AnnouncementInbox announcementInbox;
    private AnnouncementView announcementView;
    private AddressBookClient addressBookClient;
    private AddressBookPage activeAddressBookPage;
    private int activeTab = 0; // 0=Conectar, 1=Dispositivos, 2=Chat, 3=Cuenta
    private boolean favoritesExpanded = true;
    private LinearLayout favoritesListBox;
    private AddressBookClient.Device activeChatDevice;
    private TextView announcementBadge;
    private View announcementRefresh;
    private String announcementServer="";
    private static final String MOUSE_BAR_FOLLOWS_POINTER = "mouseBarFollowsPointer";
    private static final String FIXED_PICTURE = "fixedPicture";
    private static final String AUTO_PICTURE_IN_PICTURE = "autoPictureInPicture";
    private static final String RIGHT_CTRL_AS_WIN = "rightCtrlAsWin", ALT_CAPS_AS_ALT_TAB = "altCapsAsAltTab";
    private SharedPreferences preferences;
    private RecentConnections history;
    private final RecentConnectionPresence recentPresence=new RecentConnectionPresence();
    private LinearLayout recentGrid;
    private TextView recentCount, recentFilterButton;
    private String recentFilter, recentFilterServer;
    private int recentColumns=2;
    private final Runnable presenceTick=new Runnable(){public void run(){
        if(!recentPresence.isConnected())return;
        recentPresence.maintain(android.os.SystemClock.elapsedRealtime());
        mainHandler.postDelayed(this,1000);
    }};
    private RemotePreviewStore previews;
    private RemotePreviewStore.Capture previewCapture;
    private boolean previewCopying,updatingPreviewSwitch;
    private int previewAttempts;
    private Switch previewSwitch;
    private TextView clearPreviewsButton,previewCleanupError;
    private AlertDialog previewDialog;
    private final java.util.List<Runnable> previewCards=new java.util.ArrayList<>();
    private final Runnable previewChanged=this::renderPreviews;
    private NativeSession session, signaling;
    private final android.net.ConnectivityManager.NetworkCallback signalingNetwork =
        new android.net.ConnectivityManager.NetworkCallback() {
            @Override public void onAvailable(android.net.Network network) {
                runOnUiThread(() -> verifySignaling());
            }
        };
    private void verifySignaling() {
        if ((signaling == null && session == null) || !hasNetworkConsent()) return;
        boolean canResume = foreground && resumed && !isInPictureInPictureMode() &&
                getSystemService(android.net.ConnectivityManager.class).getActiveNetwork() != null;
        if (signaling != null) signaling.verifySignaling(canResume);
        if (session != null && session != signaling) session.verifySignaling(canResume);
    }
    private void markSignalingBackgrounded() {
        if (signaling != null) signaling.markBackgrounded();
        if (session != null && session != signaling) session.markBackgrounded();
    }
    private String signalingServer="", localIdentity="", signalError="";
    private int signalState=-1;
    private boolean foreground, resumed;
    private boolean keyboardCaptureRequested;
    private boolean pictureInPictureUi;
    private boolean enteredPictureInPicture;
    private BackgroundSession backgroundSession;
    private int videoWidth,videoHeight;
    private final RemotePictureInPicture pictureInPicture=new RemotePictureInPicture();
    private RemoteVideoView video;
    private SessionControls controls;
    private Dialog passwordDialog, progressDialog, privacyDialog;
    private AlertDialog disconnectDialog;
    private AlertDialog connectionDialog;
    private String pendingConnectionMessage="";
    private AlertDialog remoteUpdateDialog;
    private AlertDialog privacyUnlockDialog;
    private RemoteVersionCheck remoteVersionCheck;
    private String host, connectedRemote="", hostPlatform="", remoteClipboard="", pendingPassword="", page="home";
    private int port,selectedDisplay;
    private JSONArray displays=new JSONArray();
    private boolean muted,ready,rememberPassword;
    private boolean remoteServiceAvailable;
    private static final int PICK_FILE=41,SAVE_FILE=42;
    private NativeSession documentSession;
    private java.io.File receivedFile,documentToSave;
    private final Runnable documentTimeout=()->{if(documentSession!=null&&!foreground)end(L10n.tr("文件选择已超时，会话已结束"));};
    private RemoteVideoSettings videoSettings=new RemoteVideoSettings(1);
    private SharedPreferences sessionDefaults;
    private final android.os.Handler mainHandler=new android.os.Handler(android.os.Looper.getMainLooper());
    private Runnable videoSettingsTimeout;
    private RemoteDisplayResolutions displayResolutions=new RemoteDisplayResolutions();
    private Runnable displayResolutionTimeout;
    private final RemotePhysicalKeyboard physicalKeyboard = new RemotePhysicalKeyboard((code, down) -> {
        if (session != null) session.key(code, down);
    }, this::sendText);
    private final InputManager.InputDeviceListener inputDevices = new InputManager.InputDeviceListener() {
        @Override public void onInputDeviceAdded(int id) {}
        @Override public void onInputDeviceChanged(int id) { physicalKeyboard.releaseDevice(id); }
        @Override public void onInputDeviceRemoved(int id) {
            physicalKeyboard.releaseDevice(id);
            if (video != null) video.inputDeviceRemoved(id);
        }
    };
    private Runnable backAction;

    @Override public void onCreate(Bundle state){
        super.onCreate(state);
        getSystemService(InputManager.class).registerInputDeviceListener(inputDevices, null);
        getSystemService(android.net.ConnectivityManager.class).registerDefaultNetworkCallback(signalingNetwork);
        ui=new MobileUi(this);history=new RecentConnections(this);
        pageHost=new PageHost(this);setContentView(pageHost);
        // Session menus, editors and view-only mode can change within the
        // same window. Observe the activity tree once across reconnections.
        if (Build.VERSION.SDK_INT >= 36 && Build.VERSION.SDK_INT_FULL >= Build.VERSION_CODES_FULL.BAKLAVA_1) {
            pageHost.getViewTreeObserver().addOnGlobalLayoutListener(this::syncKeyboardCapture);
            pageHost.getViewTreeObserver().addOnGlobalFocusChangeListener((old, next) -> syncKeyboardCapture());
        }
        preferences=getSharedPreferences("settings",MODE_PRIVATE);host=preferences.getString("host","remoto.torobyte.com");port=preferences.getInt("port",9099);
        addressBookClient=new AddressBookClient(this,host,port);
        physicalKeyboard.setRightCtrlAsWin(preferences.getBoolean(RIGHT_CTRL_AS_WIN, false));
        physicalKeyboard.setAltCapsAsAltTab(preferences.getBoolean(ALT_CAPS_AS_ALT_TAB, false));
        recentPresence.sender=ids->{if(signaling!=null&&!signaling.isClosed())signaling.presenceRequest(ids);};
        recentPresence.changed=this::renderRecentConnections;
        sessionDefaults = preferences;
        remoteVersionCheck=new RemoteVersionCheck(this::showRemoteUpdate);
        appUpdates=new AppUpdateChecker(applicationVersion(),this::renderAppUpdates);
        appUpdates.setEnabled(true);
        previews=RemotePreviewStore.get(this);previews.addListener(previewChanged);previews.enforceConsent();
        announcementInbox=new AnnouncementInbox(new java.io.File(getNoBackupFilesDir(),"AnnouncementReads"));
        announcementInbox.sender=(request,id)->{if(signaling!=null&&!signaling.isClosed())signaling.announcementRequest(request,id);else announcementInbox.failed(id);};
        announcementInbox.changed=this::renderAnnouncements;
        home("");
    }
    private int dp(float value){return ui.dp(value);}
    private LinearLayout column(){return ui.column();}
    private LinearLayout row(){return ui.row();}
    private TextView text(String title,int size,boolean bold){return ui.text(title,size,bold);}
    private String serverKey(){return host+":"+port;}
    private void toast(String value){Toast.makeText(this,value,Toast.LENGTH_SHORT).show();}
    private void hideKeyboard(){((InputMethodManager)getSystemService(INPUT_METHOD_SERVICE)).hideSoftInputFromWindow(root.getWindowToken(),0);root.clearFocus();}
    // Legacy inset handling also includes the IME on non-session pages. The
    // decor-fitting call below is restricted to Android 11–14.
    @SuppressWarnings("deprecation")
    private void installRoot(String nextPage,boolean dark){
        PageHost.Motion motion=PageHost.Motion.NONE;
        if(canvas!=null&&foreground&&!page.equals(nextPage)){
            if(nextPage.equals("session"))motion=PageHost.Motion.SESSION_IN;
            else if(page.equals("session"))motion=PageHost.Motion.SESSION_OUT;
            else motion=navigatingBack||nextPage.equals("home")?PageHost.Motion.POP:PageHost.Motion.PUSH;
        }
        if(root!=null)hideKeyboard();page=nextPage;
        syncKeyboardCapture();
        // Remote controls own the IME inset. Android 11–14 otherwise also resize
        // the content, unlike Android 15's enforced edge-to-edge layout.
        if(android.os.Build.VERSION.SDK_INT>=30&&android.os.Build.VERSION.SDK_INT<35)getWindow().setDecorFitsSystemWindows(!dark);
        signalBadge=null;identitySummary=null;announcementBadge=null;announcementView=null;announcementRefresh=null;
        settingsUpdateDot=null;aboutUpdateDot=null;settingsUpdateButton=null;aboutUpdateRow=null;aboutUpdateLabel=null;
        previewSwitch=null;clearPreviewsButton=null;previewCleanupError=null;previewCards.clear();recentGrid=null;recentCount=null;recentFilterButton=null;favoritesListBox=null;
        canvas=new FrameLayout(this);canvas.setBackgroundColor(dark?Color.BLACK:BACKGROUND);
        safeArea=new FrameLayout(this);canvas.addView(safeArea,new FrameLayout.LayoutParams(-1,-1));
        root=ui.pageColumn(dark?0:nextPage.equals("home")?1200:720);
        safeArea.addView(root,new FrameLayout.LayoutParams(-1,-1,Gravity.TOP|Gravity.CENTER_HORIZONTAL));
        safeArea.setOnApplyWindowInsetsListener((view,insets)->{
            if(dark&&(pictureInPictureUi||isInPictureInPictureMode())){view.setPadding(0,0,0,0);return insets;}
            if(dark&&android.os.Build.VERSION.SDK_INT>=30){
                android.graphics.Insets bars=insets.getInsets(WindowInsets.Type.systemBars()|WindowInsets.Type.displayCutout());
                view.setPadding(bars.left,bars.top,bars.right,bars.bottom);
                if(controls!=null)controls.keyboardInsets(Math.max(0,insets.getInsets(WindowInsets.Type.ime()).bottom-bars.bottom),insets.isVisible(WindowInsets.Type.ime()),bars.bottom);
            }else view.setPadding(insets.getSystemWindowInsetLeft(),insets.getSystemWindowInsetTop(),insets.getSystemWindowInsetRight(),insets.getSystemWindowInsetBottom());return insets;
        });
        root.setFocusableInTouchMode(true);pageHost.show(canvas,motion);
        applySystemBars();
    }
    // Android 8–10 require system UI flags instead of WindowInsetsController.
    @SuppressWarnings("deprecation")
    private void applySystemBars() {
        boolean sessionPage = "session".equals(page);
        boolean immersive = sessionPage && !isInMultiWindowMode();
        if (video != null) {
            video.setSessionGestureExclusion(immersive && !isInPictureInPictureMode());
        }
        if (android.os.Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController controller = getWindow().getInsetsController();
            if (controller == null) return;
            int light = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
                    | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
            controller.setSystemBarsAppearance(sessionPage ? 0 : light, light);
            int bars = WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars();
            if (immersive) {
                controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                controller.hide(bars);
            } else {
                controller.show(bars);
            }
        } else {
            int flags = sessionPage ? 0 : View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR;
            if (immersive) flags |= View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION;
            getWindow().getDecorView().setSystemUiVisibility(flags);
        }
    }
    private EditText field(String hint,int type){
        EditText v=new EditText(this);v.setHint(hint);v.setContentDescription(hint);v.setInputType(type);v.setSingleLine(true);v.setTextSize(17);v.setTextColor(INK);v.setHintTextColor(SECONDARY);
        v.setPadding(dp(14),0,dp(14),0);v.setBackground(ui.background(BACKGROUND,12));v.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);return v;
    }
    private LinearLayout navigation(String title,Runnable back){
        LinearLayout bar=row();bar.setPadding(dp(12),0,dp(12),0);root.addView(bar,ui.size(-1,56));
        bar.addView(ui.iconButton("back",L10n.tr("返回"),this::navigateBack),ui.size(44,44));
        TextView label=text(title,17,true);label.setGravity(Gravity.CENTER);label.setSingleLine();label.setEllipsize(TextUtils.TruncateAt.END);bar.addView(label,new LinearLayout.LayoutParams(0,-1,1));
        bar.addView(new View(this),ui.size(44,44));backAction=back;return bar;
    }
    LinearLayout formPage(String name,String title,Runnable back){
        installRoot(name,false);navigation(title,back);ScrollView scroll=new ScrollView(this);scroll.setFillViewport(true);root.addView(scroll,new LinearLayout.LayoutParams(-1,0,1));
        LinearLayout content=column();content.setPadding(dp(20),dp(16),dp(20),dp(28));scroll.addView(content);return content;
    }
    LinearLayout section(LinearLayout content,String title){
        return section(content,title,12);
    }
    private LinearLayout section(LinearLayout content,String title,int radius){
        return section(content,title,radius,null);
    }
    private LinearLayout section(LinearLayout content,String title,int radius,String help){
        if(!title.isEmpty()){
            TextView label=text(title,13,false);label.setTextColor(SECONDARY);label.setPadding(dp(16),dp(12),0,dp(8));
            if(help!=null)label.setTooltipText(help);
            content.addView(label);
        }
        LinearLayout card=column();ui.card(card,radius);content.addView(card);return card;
    }
    void footer(LinearLayout content,String title){TextView v=text(title,12,false);v.setTextColor(SECONDARY);v.setLineSpacing(dp(3),1);v.setPadding(dp(16),dp(8),dp(16),dp(16));content.addView(v);}
    LinearLayout link(LinearLayout parent,String title,String detail,Runnable action){
        LinearLayout item=linkRow(parent,title,detail);
        item.setOnClickListener(v->action.run());
        return item;
    }
    private LinearLayout linkRow(LinearLayout parent,String title,String detail){
        LinearLayout item=row();item.setPadding(dp(16),dp(14),dp(12),dp(14));item.setMinimumHeight(dp(48));
        item.addView(text(title,16,false),new LinearLayout.LayoutParams(0,-2,1));TextView value=text(detail,15,false);value.setTextColor(SECONDARY);item.addView(value);
        TextView chevron=text(" ›",23,false);chevron.setTextColor(0xFFB7B7BD);item.addView(chevron);item.setContentDescription(title+(detail.isEmpty()?"":"，"+detail));item.setClickable(true);item.setFocusable(true);parent.addView(item);
        return item;
    }
    private boolean isTablet(){
        boolean tablet=getResources().getConfiguration().smallestScreenWidthDp>=600;
        if(android.os.Build.VERSION.SDK_INT>=30){
            android.graphics.Rect bounds=getWindowManager().getMaximumWindowMetrics().getBounds();
            tablet|=Math.min(bounds.width(),bounds.height())>=dp(600);
        }
        return tablet;
    }
    @android.annotation.SuppressLint("SourceLockedOrientationActivity") // Phones keep the portrait home; tablets and multi-window follow user rotation settings.
    private void updateHomeOrientation(){
        int orientation=isTablet()||isInMultiWindowMode()?ActivityInfo.SCREEN_ORIENTATION_FULL_USER:ActivityInfo.SCREEN_ORIENTATION_PORTRAIT;
        if(getRequestedOrientation()!=orientation)setRequestedOrientation(orientation);
    }
    private void home(String message){
        if (activeTab == 1) { devicesTab(); return; }
        if (activeTab == 2) { chatTab(); return; }
        if (activeTab == 3) { accountTab(); return; }
        connectTab(message);
    }

    private void switchTab(int tab) {
        activeTab = tab;
        activeChatDevice = null;
        if (tab == 0) connectTab("");
        else if (tab == 1) devicesTab();
        else if (tab == 2) chatTab();
        else accountTab();
    }

    private View buildSettingsButton() {
        FrameLayout settingsButton = (FrameLayout) ui.iconButton("settings", L10n.tr("设置"), this::settings);
        settingsButton.setBackgroundColor(Color.TRANSPARENT);
        settingsButton.setClipChildren(false);
        settingsUpdateButton = settingsButton;
        TextView updateBadge = text("!", 10, true);
        updateBadge.setTextColor(Color.WHITE);
        updateBadge.setGravity(Gravity.CENTER);
        updateBadge.setIncludeFontPadding(false);
        updateBadge.setBackground(ui.background(RED, 8));
        updateBadge.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        settingsUpdateDot = updateBadge;
        FrameLayout.LayoutParams updatePosition = new FrameLayout.LayoutParams(dp(16), dp(16), Gravity.TOP | Gravity.END);
        updatePosition.topMargin = -dp(2);
        updatePosition.setMarginEnd(-dp(3));
        settingsButton.addView(settingsUpdateDot, updatePosition);
        renderAppUpdates();
        return settingsButton;
    }

    private void attachBottomNav(int selected) {
        LinearLayout bar = row();
        bar.setBackgroundColor(TORO_NAVY);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(4), dp(6), dp(4), dp(6));

        String[] icons = {"swap", "devices", "chat", "apps"};
        String[] labels = {
                L10n.isEnglish() ? "Connect" : "Conectar",
                L10n.isEnglish() ? "Devices" : "Dispositivos",
                "Chat",
                L10n.isEnglish() ? "Account" : "Cuenta"
        };
        for (int i = 0; i < 4; i++) {
            final int tabIndex = i;
            boolean active = (i == selected);
            LinearLayout item = column();
            item.setGravity(Gravity.CENTER);
            item.setPadding(dp(2), dp(2), dp(2), dp(2));

            FrameLayout iconBox = new FrameLayout(this);
            if (active) {
                iconBox.setBackground(ui.background(BLUE, 8));
            }
            iconBox.addView(ui.icon(icons[i], active ? Color.WHITE : 0xFFA6C0E4),
                    new FrameLayout.LayoutParams(dp(20), dp(20), Gravity.CENTER));
            LinearLayout.LayoutParams iconParams = new LinearLayout.LayoutParams(dp(42), dp(28));
            iconParams.gravity = Gravity.CENTER_HORIZONTAL;
            item.addView(iconBox, iconParams);
            ui.gap(item, 4);

            TextView lbl = text(labels[i], 11, active);
            lbl.setTextColor(active ? Color.WHITE : 0xFFA6C0E4);
            lbl.setGravity(Gravity.CENTER);
            lbl.setSingleLine(true);
            lbl.setEllipsize(TextUtils.TruncateAt.END);
            LinearLayout.LayoutParams lblParams = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lblParams.gravity = Gravity.CENTER_HORIZONTAL;
            item.addView(lbl, lblParams);

            item.setClickable(true);
            item.setFocusable(true);
            item.setOnClickListener(v -> {
                if (activeTab != tabIndex) switchTab(tabIndex);
            });
            bar.addView(item, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1));
        }
        root.addView(bar, ui.size(-1, 64));
    }

    private void connectTab(String message) {
        activeTab = 0;
        backAction = null;
        updateHomeOrientation();
        installRoot("home", false);
        canvas.setBackgroundColor(Color.WHITE);

        // Top Brand Header: Torobyte horizontal logo + connection badge + Settings gear
        LinearLayout toolbar = row();
        toolbar.setBackgroundColor(Color.WHITE);
        toolbar.setPadding(dp(18), dp(6), dp(14), dp(6));
        toolbar.setClipChildren(false);
        toolbar.setClipToPadding(false);

        ImageView brandLogo = new ImageView(this);
        BrandingCache.applyLogo(this, brandLogo, R.drawable.torobyte_logo_light);
        BrandingCache.refreshAsync(this, () -> BrandingCache.applyLogo(this, brandLogo, R.drawable.torobyte_logo_light));
        brandLogo.setScaleType(ImageView.ScaleType.FIT_START);
        brandLogo.setAdjustViewBounds(true);
        toolbar.addView(brandLogo, ui.size(164, 38));

        toolbar.addView(new View(this), new LinearLayout.LayoutParams(0, 1, 1));

        signalBadge = text("", 11, true);
        signalBadge.setGravity(Gravity.CENTER);
        signalBadge.setPadding(dp(9), 0, dp(9), 0);
        signalBadge.setSingleLine(true);
        signalBadge.setOnClickListener(v -> {
            if (!preferences.getBoolean("networkConsent", false)) consent(this::renderSignaling);
            else if (signalState == 1) toast(L10n.isEnglish() ? "Connected" : "Conectado");
            else { stopSignaling(); ensureSignaling(); }
        });
        renderSignaling();
        toolbar.addView(signalBadge, ui.size(-2, 28));
        toolbar.addView(new View(this), ui.size(6, 1));
        toolbar.addView(buildSettingsButton(), ui.size(40, 40));
        root.addView(toolbar, ui.size(-1, 56));

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setBackgroundColor(Color.WHITE);
        LinearLayout content = column();
        content.setPadding(dp(18), dp(6), dp(18), dp(22));
        scroll.addView(content);
        root.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));

        // Subtitle ("Conectarse para proporcionar soporte")
        TextView heroTitle = text(
                L10n.isEnglish() ? "Connect to provide support" : "Conectarse para proporcionar soporte",
                15, false);
        heroTitle.setTextColor(INK);
        heroTitle.setGravity(Gravity.CENTER);
        content.addView(heroTitle, ui.size(-1, -2));
        ui.gap(content, 16);

        // TeamViewer-style Soft Blue Branded Hero Banner with Torobyte Monitor & Emblem
        FrameLayout heroCard = new FrameLayout(this);
        heroCard.setBackground(ui.background(TORO_SOFT_BLUE, 18));
        LinearLayout heroInner = row();
        heroInner.setGravity(Gravity.CENTER);
        FrameLayout monitorFrame = new FrameLayout(this);
        GradientDrawable monitorBg = ui.background(TORO_NAVY, 20);
        monitorBg.setStroke(dp(4), BLUE);
        monitorFrame.setBackground(monitorBg);
        ImageView heroIcon = new ImageView(this);
        heroIcon.setImageResource(R.drawable.torobyte_icon_white);
        heroIcon.setScaleType(ImageView.ScaleType.FIT_CENTER);
        monitorFrame.addView(heroIcon, new FrameLayout.LayoutParams(dp(58), dp(58), Gravity.CENTER));
        heroInner.addView(monitorFrame, ui.size(164, 108));
        heroCard.addView(heroInner, new FrameLayout.LayoutParams(-1, -1));
        content.addView(heroCard, ui.size(-1, 152));
        ui.gap(content, 18);

        // Outlined Partner ID Input Box with inline connect swap-arrows button
        LinearLayout idBox = row();
        GradientDrawable idBoxBg = ui.background(Color.WHITE, 12);
        idBoxBg.setStroke(dp(1), 0xFFCBD5E1);
        idBox.setBackground(idBoxBg);
        idBox.setPadding(dp(14), 0, dp(6), 0);

        remote = new EditText(this);
        remote.setHint(L10n.isEnglish() ? "Enter partner ID" : "Introducir ID de interlocutor");
        remote.setContentDescription(remote.getHint());
        remote.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        remote.setImeOptions(remote.getImeOptions() | android.view.inputmethod.EditorInfo.IME_FLAG_FORCE_ASCII);
        remote.setSingleLine(true);
        remote.setTextSize(16);
        remote.setTextColor(INK);
        remote.setHintTextColor(SECONDARY);
        remote.setBackgroundColor(Color.TRANSPARENT);
        remote.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);
        remote.setText(formatId(preferences.getString("lastRemote", "")));
        remote.setOnFocusChangeListener((view, focused) -> {
            GradientDrawable shape = ui.background(Color.WHITE, 12);
            shape.setStroke(dp(focused ? 2 : 1), focused ? BLUE : 0xFFCBD5E1);
            idBox.setBackground(shape);
        });
        idBox.addView(remote, new LinearLayout.LayoutParams(0, dp(52), 1));

        FrameLayout connectIconBtn = new FrameLayout(this);
        connectIconBtn.setContentDescription(L10n.tr("连接"));
        connectIconBtn.addView(ui.icon("swap", BLUE), new FrameLayout.LayoutParams(dp(22), dp(22), Gravity.CENTER));
        connectIconBtn.setClickable(true);
        connectIconBtn.setFocusable(true);
        connectIconBtn.setOnClickListener(v -> promptConnection(id()));
        idBox.addView(connectIconBtn, ui.size(44, 44));
        content.addView(idBox, ui.size(-1, 54));

        Runnable updateConnectBtn = () -> {
            boolean ok = !id().isEmpty();
            connectIconBtn.setEnabled(ok);
            connectIconBtn.setAlpha(ok ? 1f : 0.35f);
        };
        updateConnectBtn.run();
        remote.addTextChangedListener(new TextWatcher() {
            boolean editing;
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            public void onTextChanged(CharSequence s, int start, int before, int count) { updateConnectBtn.run(); }
            public void afterTextChanged(Editable value) {
                if (editing) return;
                String formatted = formatId(value.toString());
                if (!formatted.equals(value.toString())) {
                    editing = true;
                    int cursor = remote.getSelectionStart();
                    int digits = value.subSequence(0, Math.max(0, cursor)).toString().replaceAll("[^0-9]", "").length();
                    remote.setText(formatted);
                    remote.setSelection(Math.min(formatted.length(), digits + Math.max(0, digits - 1) / 3));
                    editing = false;
                }
            }
        });
        ui.gap(content, 18);

        // Card 1: "Favoritos" (mirrors TeamViewer "Tus sesiones")
        LinearLayout favCard = column();
        ui.card(favCard, 14);
        LinearLayout favHeader = row();
        favHeader.setPadding(dp(16), dp(14), dp(16), dp(14));
        favHeader.addView(ui.icon("star", TORO_AMBER), ui.size(18, 18));
        favHeader.addView(new View(this), ui.size(12, 1));
        TextView favTitle = text(L10n.isEnglish() ? "Favorite devices" : "Tus favoritos", 15, false);
        favTitle.setTextColor(SECONDARY);
        favHeader.addView(favTitle, new LinearLayout.LayoutParams(0, -2, 1));
        View chevron = ui.icon(favoritesExpanded ? "chevron_up" : "chevron_down", SECONDARY);
        favHeader.addView(chevron, ui.size(18, 18));
        favHeader.setClickable(true);
        favHeader.setFocusable(true);
        favHeader.setOnClickListener(v -> {
            favoritesExpanded = !favoritesExpanded;
            connectTab("");
        });
        favCard.addView(favHeader);

        favoritesListBox = column();
        favoritesListBox.setVisibility(favoritesExpanded ? View.VISIBLE : View.GONE);
        favCard.addView(favoritesListBox);
        renderHomeFavorites();
        content.addView(favCard);
        ui.gap(content, 16);

        // Card 2: "Últimas conexiones" (mirrors TeamViewer bottom card)
        LinearLayout recentCardBox = column();
        ui.card(recentCardBox, 14);
        JSONArray records = history.list(serverKey());
        recentPresence.watch(records, android.os.SystemClock.elapsedRealtime());
        if (!serverKey().equals(recentFilterServer)) {
            recentFilter = null;
            recentFilterServer = serverKey();
        }
        LinearLayout recHeader = row();
        recHeader.setPadding(dp(16), dp(14), dp(14), dp(14));
        recHeader.addView(ui.icon("history", SECONDARY), ui.size(18, 18));
        recHeader.addView(new View(this), ui.size(12, 1));
        TextView recTitle = text(L10n.isEnglish() ? "Recent connections" : "Últimas conexiones", 15, false);
        recTitle.setTextColor(SECONDARY);
        recHeader.addView(recTitle, new LinearLayout.LayoutParams(0, -2, 1));
        if (records.length() > 0) {
            recentCount = text("", 11, false);
            recentCount.setTextColor(SECONDARY);
            recHeader.addView(recentCount);
            recentFilterButton = text("", 12, true);
            recentFilterButton.setTextColor(BLUE);
            recentFilterButton.setPadding(dp(8), 0, 0, 0);
            recentFilterButton.setOnClickListener(v -> showRecentFilter());
            recHeader.addView(recentFilterButton);
        }
        recentCardBox.addView(recHeader);
        ui.divider(recentCardBox);

        recentGrid = column();
        recentCardBox.addView(recentGrid);
        renderRecentConnections();
        content.addView(recentCardBox);

        // Background refresh of synced account favorites if logged in
        if (addressBookClient != null && addressBookClient.isLoggedIn()
                && addressBookClient.getCachedFolders().isEmpty()) {
            addressBookClient.fetchAll(new AddressBookClient.Callback<AddressBookClient.Snapshot>() {
                @Override public void onSuccess(AddressBookClient.Snapshot result) {
                    if (activeTab == 0 && favoritesListBox != null) renderHomeFavorites();
                }
                @Override public void onError(String m, boolean unauth) {}
            });
        }

        attachBottomNav(0);
        if (!message.isEmpty()) pendingConnectionMessage = message;
        showConnectionMessage();
    }

    private void renderHomeFavorites() {
        if (favoritesListBox == null) return;
        favoritesListBox.removeAllViews();
        ui.divider(favoritesListBox);
        if (addressBookClient == null || !addressBookClient.isLoggedIn()) {
            LinearLayout row = row();
            row.setPadding(dp(16), dp(14), dp(16), dp(14));
            row.addView(ui.icon("user", BLUE), ui.size(20, 20));
            row.addView(new View(this), ui.size(12, 1));
            TextView tv = text(L10n.isEnglish()
                    ? "Sign in with your technician account to sync favorites"
                    : "Inicia sesión de técnico para ver tus favoritos", 13, false);
            tv.setTextColor(BLUE);
            row.addView(tv, new LinearLayout.LayoutParams(0, -2, 1));
            row.setClickable(true);
            row.setFocusable(true);
            row.setOnClickListener(v -> switchTab(1));
            favoritesListBox.addView(row);
            return;
        }
        List<AddressBookClient.Device> favs = addressBookClient.getFavoriteDevices();
        if (favs.isEmpty()) {
            TextView empty = text(L10n.isEnglish()
                    ? "Mark devices with ★ in Devices to see them here."
                    : "Marca equipos con ★ en Dispositivos para acceso rápido.", 13, false);
            empty.setTextColor(SECONDARY);
            empty.setPadding(dp(16), dp(14), dp(16), dp(14));
            favoritesListBox.addView(empty);
            return;
        }
        int limit = Math.min(favs.size(), 5);
        for (int i = 0; i < limit; i++) {
            AddressBookClient.Device d = favs.get(i);
            if (i > 0) ui.divider(favoritesListBox);
            LinearLayout r = row();
            r.setPadding(dp(16), dp(12), dp(12), dp(12));

            FrameLayout badge = new FrameLayout(this);
            badge.setBackground(ui.background(d.online ? 0xFFE6F6EC : TORO_SOFT_BLUE, 20));
            String initials = d.name.length() >= 2 ? d.name.substring(0, 2).toUpperCase() : "TB";
            TextView initTv = text(initials, 13, true);
            initTv.setTextColor(d.online ? GREEN : TORO_NAVY);
            badge.addView(initTv, new FrameLayout.LayoutParams(-2, -2, Gravity.CENTER));
            r.addView(badge, ui.size(38, 38));
            r.addView(new View(this), ui.size(12, 1));

            LinearLayout info = column();
            TextView n = text(d.name, 15, true);
            n.setTextColor(INK);
            n.setSingleLine(true);
            n.setEllipsize(TextUtils.TruncateAt.END);
            info.addView(n);
            TextView idTv = text(formatId(d.deviceId) + (d.online ? " · En línea" : " · Desconectado"), 12, false);
            idTv.setTextColor(d.online ? GREEN : SECONDARY);
            info.addView(idTv);
            r.addView(info, new LinearLayout.LayoutParams(0, -2, 1));

            FrameLayout go = new FrameLayout(this);
            go.addView(ui.icon("swap", BLUE), new FrameLayout.LayoutParams(dp(20), dp(20), Gravity.CENTER));
            go.setClickable(true);
            go.setFocusable(true);
            go.setOnClickListener(v -> connectFromAddressBook(d.deviceId, d.password));
            r.addView(go, ui.size(40, 40));

            r.setClickable(true);
            r.setFocusable(true);
            r.setOnClickListener(v -> connectFromAddressBook(d.deviceId, d.password));
            favoritesListBox.addView(r);
        }
    }

    private void devicesTab() {
        activeTab = 1;
        backAction = () -> switchTab(0);
        updateHomeOrientation();
        installRoot("addressbook", false);
        canvas.setBackgroundColor(Color.WHITE);

        // Header: "Dispositivos" + Search icon + Settings gear (exact match to Screenshot #1)
        LinearLayout header = row();
        header.setBackgroundColor(Color.WHITE);
        header.setPadding(dp(18), dp(8), dp(12), dp(6));
        header.setClipChildren(false);
        header.setClipToPadding(false);

        TextView title = text(L10n.isEnglish() ? "Devices" : "Dispositivos", 22, true);
        title.setTextColor(TORO_NAVY);
        header.addView(title, new LinearLayout.LayoutParams(0, -2, 1));

        FrameLayout searchBtn = new FrameLayout(this);
        searchBtn.addView(ui.icon("search", TORO_NAVY), new FrameLayout.LayoutParams(dp(22), dp(22), Gravity.CENTER));
        searchBtn.setClickable(true);
        searchBtn.setFocusable(true);
        searchBtn.setOnClickListener(v -> {
            if (activeAddressBookPage != null) activeAddressBookPage.toggleSearch();
        });
        header.addView(searchBtn, ui.size(40, 40));
        header.addView(new View(this), ui.size(4, 1));
        header.addView(buildSettingsButton(), ui.size(40, 40));
        root.addView(header, ui.size(-1, 56));

        // Body with Floating "+" Action Button (exact match to Screenshot #1!)
        FrameLayout bodyFrame = new FrameLayout(this);
        bodyFrame.setBackgroundColor(Color.WHITE);

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        LinearLayout content = column();
        scroll.addView(content);
        bodyFrame.addView(scroll, new FrameLayout.LayoutParams(-1, -1));

        activeAddressBookPage = new AddressBookPage(this, ui, addressBookClient, new AddressBookPage.Host() {
            @Override public void onConnectDevice(String deviceId, String savedPassword) {
                connectFromAddressBook(deviceId, savedPassword);
            }
            @Override public void onOpenChat(AddressBookClient.Device device) {
                activeChatDevice = device;
                activeTab = 2;
                chatTab();
            }
        });
        activeAddressBookPage.renderInto(content);

        // Floating "+" card button bottom-right
        FrameLayout fab = new FrameLayout(this);
        GradientDrawable fabBg = ui.background(0xFFF0F7FF, 16);
        fabBg.setStroke(dp(1), 0xFFD0E4F7);
        fab.setBackground(fabBg);
        fab.setElevation(dp(6));
        fab.addView(ui.icon("plus", TORO_NAVY), new FrameLayout.LayoutParams(dp(24), dp(24), Gravity.CENTER));
        fab.setClickable(true);
        fab.setFocusable(true);
        fab.setOnClickListener(v -> {
            if (activeAddressBookPage != null) activeAddressBookPage.showQuickAddMenu();
        });
        FrameLayout.LayoutParams fabParams = new FrameLayout.LayoutParams(dp(56), dp(56), Gravity.BOTTOM | Gravity.END);
        fabParams.bottomMargin = dp(18);
        fabParams.setMarginEnd(dp(18));
        bodyFrame.addView(fab, fabParams);

        root.addView(bodyFrame, new LinearLayout.LayoutParams(-1, 0, 1));
        attachBottomNav(1);
    }

    private void chatTab() {
        activeTab = 2;
        backAction = activeChatDevice != null ? () -> { activeChatDevice = null; chatTab(); } : () -> switchTab(0);
        updateHomeOrientation();
        installRoot("chat", false);
        canvas.setBackgroundColor(Color.WHITE);

        if (activeChatDevice != null) {
            renderChatConversation(activeChatDevice);
            return;
        }

        LinearLayout header = row();
        header.setBackgroundColor(Color.WHITE);
        header.setPadding(dp(18), dp(8), dp(12), dp(6));
        TextView title = text("Chat", 22, true);
        title.setTextColor(TORO_NAVY);
        header.addView(title, new LinearLayout.LayoutParams(0, -2, 1));
        header.addView(buildSettingsButton(), ui.size(40, 40));
        root.addView(header, ui.size(-1, 56));
        ui.divider(root);

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        LinearLayout content = column();
        scroll.addView(content);
        root.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));

        if (addressBookClient == null || !addressBookClient.isLoggedIn()) {
            LinearLayout box = column();
            box.setGravity(Gravity.CENTER);
            box.setPadding(dp(28), dp(48), dp(28), dp(48));
            box.addView(ui.icon("chat", BLUE), ui.size(42, 42));
            ui.gap(box, 12);
            TextView t = text(L10n.isEnglish() ? "Pre-connection Support Chat" : "Chat previo al soporte remoto", 17, true);
            t.setTextColor(TORO_NAVY);
            box.addView(t);
            ui.gap(box, 6);
            TextView sub = text(L10n.isEnglish()
                    ? "Sign in to chat with your saved devices before starting remote control (15-day history)."
                    : "Inicia sesión para chatear con tus equipos antes de conectarte (historial de 15 días).", 13, false);
            sub.setTextColor(SECONDARY);
            sub.setGravity(Gravity.CENTER);
            box.addView(sub);
            ui.gap(box, 18);
            box.addView(ui.primary(L10n.isEnglish() ? "Sign in" : "Iniciar sesión", () -> switchTab(1)), ui.size(200, 46));
            content.addView(box);
        } else {
            List<AddressBookClient.Device> all = new ArrayList<>();
            for (AddressBookClient.Folder f : addressBookClient.getCachedFolders()) all.addAll(f.devices);
            if (all.isEmpty()) {
                TextView loadingTv = text(L10n.isEnglish() ? "Loading devices…" : "Cargando equipos…", 14, false);
                loadingTv.setTextColor(SECONDARY);
                loadingTv.setGravity(Gravity.CENTER);
                loadingTv.setPadding(dp(20), dp(40), dp(20), dp(40));
                content.addView(loadingTv);
                addressBookClient.fetchAll(new AddressBookClient.Callback<AddressBookClient.Snapshot>() {
                    @Override public void onSuccess(AddressBookClient.Snapshot result) {
                        if (activeTab == 2 && activeChatDevice == null) chatTab();
                    }
                    @Override public void onError(String m, boolean unauth) {}
                });
            } else {
                for (AddressBookClient.Device d : all) {
                    LinearLayout r = row();
                    r.setPadding(dp(16), dp(13), dp(14), dp(13));
                    ImageView av = new ImageView(this);
                    BrandingCache.applyMascot(this, av, R.drawable.torobyte_mascot);
                    av.setScaleType(ImageView.ScaleType.CENTER_CROP);
                    r.addView(av, ui.size(40, 40));
                    r.addView(new View(this), ui.size(12, 1));
                    LinearLayout info = column();
                    TextView name = text(d.name, 15, true);
                    name.setTextColor(INK);
                    info.addView(name);
                    TextView sub = text("ID " + formatId(d.deviceId) + " · " + (d.online ? "En línea" : "Historial 15 días"), 12, false);
                    sub.setTextColor(d.online ? GREEN : SECONDARY);
                    info.addView(sub);
                    r.addView(info, new LinearLayout.LayoutParams(0, -2, 1));
                    r.addView(ui.icon("chat", BLUE), ui.size(20, 20));
                    r.setClickable(true);
                    r.setFocusable(true);
                    r.setOnClickListener(v -> {
                        activeChatDevice = d;
                        chatTab();
                    });
                    content.addView(r);
                    ui.divider(content);
                }
            }
        }
        attachBottomNav(2);
    }

    private void renderChatConversation(AddressBookClient.Device device) {
        LinearLayout header = row();
        header.setBackgroundColor(TORO_NAVY);
        header.setPadding(dp(10), dp(8), dp(12), dp(8));
        FrameLayout backBtn = new FrameLayout(this);
        backBtn.addView(ui.icon("back", Color.WHITE), new FrameLayout.LayoutParams(dp(20), dp(20), Gravity.CENTER));
        backBtn.setOnClickListener(v -> { activeChatDevice = null; chatTab(); });
        header.addView(backBtn, ui.size(38, 38));
        LinearLayout titleCol = column();
        TextView name = text(device.name, 15, true);
        name.setTextColor(Color.WHITE);
        titleCol.addView(name);
        TextView sub = text("ID " + formatId(device.deviceId) + " · Historial 15 días", 11, false);
        sub.setTextColor(0xFFA6C0E4);
        titleCol.addView(sub);
        header.addView(titleCol, new LinearLayout.LayoutParams(0, -2, 1));
        TextView connBtn = text("Conectar", 12, true);
        connBtn.setTextColor(Color.WHITE);
        connBtn.setBackground(ui.background(BLUE, 8));
        connBtn.setPadding(dp(12), dp(7), dp(12), dp(7));
        connBtn.setOnClickListener(v -> connectFromAddressBook(device.deviceId, device.password));
        header.addView(connBtn);
        root.addView(header, ui.size(-1, 56));

        ScrollView msgScroll = new ScrollView(this);
        msgScroll.setBackgroundColor(BACKGROUND);
        LinearLayout msgList = column();
        msgList.setPadding(dp(14), dp(14), dp(14), dp(14));
        msgScroll.addView(msgList);
        root.addView(msgScroll, new LinearLayout.LayoutParams(-1, 0, 1));

        Runnable loadMessages = () -> addressBookClient.fetchChatHistory(device.deviceId,
                new AddressBookClient.Callback<List<AddressBookClient.ChatMessage>>() {
                    @Override public void onSuccess(List<AddressBookClient.ChatMessage> list) {
                        msgList.removeAllViews();
                        if (list.isEmpty()) {
                            TextView empty = text("No hay mensajes recientes con este equipo.", 13, false);
                            empty.setTextColor(SECONDARY);
                            empty.setGravity(Gravity.CENTER);
                            empty.setPadding(dp(12), dp(30), dp(12), dp(30));
                            msgList.addView(empty);
                            return;
                        }
                        for (AddressBookClient.ChatMessage m : list) {
                            LinearLayout wrap = column();
                            wrap.setGravity(m.fromTech ? Gravity.END : Gravity.START);
                            TextView bubble = text(m.text, 14, false);
                            bubble.setTextColor(m.fromTech ? Color.WHITE : INK);
                            bubble.setBackground(ui.background(m.fromTech ? BLUE : Color.WHITE, 14));
                            bubble.setPadding(dp(12), dp(9), dp(12), dp(9));
                            wrap.addView(bubble, ui.size(-2, -2));
                            msgList.addView(wrap);
                            ui.gap(msgList, 8);
                        }
                        msgScroll.post(() -> msgScroll.fullScroll(View.FOCUS_DOWN));
                    }
                    @Override public void onError(String m, boolean unauth) {}
                });
        loadMessages.run();

        LinearLayout composer = row();
        composer.setBackgroundColor(Color.WHITE);
        composer.setPadding(dp(12), dp(8), dp(12), dp(8));
        EditText input = field("Escribe un mensaje…", InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        composer.addView(input, new LinearLayout.LayoutParams(0, dp(44), 1));
        composer.addView(new View(this), ui.size(8, 1));
        TextView send = ui.primary("Enviar", () -> {
            String txt = input.getText().toString().trim();
            if (txt.isEmpty()) return;
            input.setText("");
            addressBookClient.sendChatMessage(device.deviceId, txt, new AddressBookClient.Callback<Boolean>() {
                @Override public void onSuccess(Boolean ok) { loadMessages.run(); }
                @Override public void onError(String m, boolean unauth) { toast(m); }
            });
        });
        composer.addView(send, ui.size(78, 44));
        root.addView(composer, ui.size(-1, 60));
    }

    private void accountTab() {
        activeTab = 3;
        backAction = () -> switchTab(0);
        updateHomeOrientation();
        installRoot("account", false);
        canvas.setBackgroundColor(BACKGROUND);

        LinearLayout header = row();
        header.setBackgroundColor(Color.WHITE);
        header.setPadding(dp(18), dp(8), dp(12), dp(6));
        TextView title = text(L10n.isEnglish() ? "Torobyte Account" : "Mi Cuenta", 22, true);
        title.setTextColor(TORO_NAVY);
        header.addView(title, new LinearLayout.LayoutParams(0, -2, 1));
        header.addView(buildSettingsButton(), ui.size(40, 40));
        root.addView(header, ui.size(-1, 56));

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        LinearLayout content = column();
        content.setPadding(dp(16), dp(16), dp(16), dp(24));
        scroll.addView(content);
        root.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));

        // Branded Torobyte Profile Card
        LinearLayout profileCard = column();
        profileCard.setPadding(dp(18), dp(18), dp(18), dp(18));
        GradientDrawable grad = new GradientDrawable(GradientDrawable.Orientation.TL_BR, new int[]{TORO_NAVY, BLUE});
        grad.setCornerRadius(dp(16));
        profileCard.setBackground(grad);

        LinearLayout profRow = row();
        ImageView mascot = new ImageView(this);
        BrandingCache.applyMascot(this, mascot, R.drawable.torobyte_mascot);
        mascot.setScaleType(ImageView.ScaleType.CENTER_CROP);
        profRow.addView(mascot, ui.size(54, 54));
        profRow.addView(new View(this), ui.size(14, 1));

        LinearLayout pInfo = column();
        AddressBookClient.User u = addressBookClient != null ? addressBookClient.getCurrentUser() : null;
        if (u != null && addressBookClient.isLoggedIn()) {
            TextView name = text(u.displayName.isEmpty() ? u.username : u.displayName, 18, true);
            name.setTextColor(Color.WHITE);
            pInfo.addView(name);
            TextView meta = text("@" + u.username + " · " + u.roleLabel(), 12, false);
            meta.setTextColor(0xFFD6E9FF);
            pInfo.addView(meta);
            ui.gap(pInfo, 6);
            TextView plan = text(u.planLabel(), 12, true);
            plan.setTextColor(Color.WHITE);
            plan.setBackground(ui.background(0x33FFFFFF, 8));
            plan.setPadding(dp(8), dp(3), dp(8), dp(3));
            pInfo.addView(plan, ui.size(-2, -2));
        } else {
            TextView name = text("Torobyte Remoto", 18, true);
            name.setTextColor(Color.WHITE);
            pInfo.addView(name);
            TextView meta = text("Sesión sin cuenta de técnico", 12, false);
            meta.setTextColor(0xFFD6E9FF);
            pInfo.addView(meta);
        }
        profRow.addView(pInfo, new LinearLayout.LayoutParams(0, -2, 1));
        profileCard.addView(profRow);
        content.addView(profileCard);
        ui.gap(content, 16);

        LinearLayout actionsCard = column();
        ui.card(actionsCard, 14);
        if (u != null && addressBookClient.isLoggedIn()) {
            String qsUrl = "https://" + addressBookClient.getHost() + "/soporte/" + u.username;
            link(actionsCard, "Enlace de Soporte Rápido", "Copiar", () -> {
                ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
                if (cm != null) cm.setPrimaryClip(ClipData.newPlainText("Soporte Rápido", qsUrl));
                toast("Enlace copiado: " + qsUrl);
            });
            ui.divider(actionsCard);
            link(actionsCard, "Sincronizar equipos ahora", "", () -> {
                toast("Sincronizando…");
                addressBookClient.fetchAll(new AddressBookClient.Callback<AddressBookClient.Snapshot>() {
                    @Override public void onSuccess(AddressBookClient.Snapshot r) {
                        toast("Equipos sincronizados (" + r.folders.size() + " empresas)");
                    }
                    @Override public void onError(String m, boolean unauth) { toast(m); }
                });
            });
            ui.divider(actionsCard);
        } else {
            link(actionsCard, "Iniciar sesión de técnico", "2FA", () -> switchTab(1));
            ui.divider(actionsCard);
        }
        link(actionsCard, "Configuración de la app", "", this::settings);
        ui.divider(actionsCard);
        link(actionsCard, "Acerca de Torobyte Remoto", applicationVersion(), this::about);
        if (u != null && addressBookClient.isLoggedIn()) {
            ui.divider(actionsCard);
            TextView logout = ui.action("Cerrar sesión", RED, () -> addressBookClient.logout(() -> {
                toast("Sesión cerrada");
                accountTab();
            }));
            actionsCard.addView(logout, ui.size(-1, 48));
        }
        content.addView(actionsCard);

        attachBottomNav(3);
    }
    private void showConnectionMessage(){
        if(pendingConnectionMessage.isEmpty()||!foreground||isFinishing()||isDestroyed())return;
        if(connectionDialog!=null)connectionDialog.dismiss();
        connectionDialog=new AlertDialog.Builder(this).setTitle(L10n.tr("连接提示")).setMessage(pendingConnectionMessage).setPositiveButton(L10n.tr("确定"),null).create();
        connectionDialog.setOnDismissListener(dialog->connectionDialog=null);
        pendingConnectionMessage="";connectionDialog.show();
    }
    private String id(){if(remote==null)return "";String value=remote.getText().toString().trim();return value.matches("[0-9 ]+")?value.replace(" ",""):value;}
    static String formatId(String value) {
        String target = value.replace(" ", "");
        return target.matches("[0-9]{1,9}") ? target.replaceAll("(.{3})(?=.)", "$1 ") : value;
    }
    private void renderRecentConnections(){
        if(recentGrid==null)return;
        JSONArray all = history.list(serverKey());
        if (recentFilter != null && !recentFilter.isEmpty() && !RecentConnections.availableGroups(all).contains(recentFilter)) {
            recentFilter = null;
        }
        JSONArray records = recentPresence.ordered(all, android.os.SystemClock.elapsedRealtime());
        if (recentFilter != null) {
            JSONArray filtered = new JSONArray();
            for (int i = 0; i < records.length(); i++) {
                JSONObject item = records.optJSONObject(i);
                Set<String> groups = RecentConnections.groups(item);
                if (recentFilter.isEmpty() ? groups.isEmpty() : groups.contains(recentFilter)) filtered.put(item);
            }
            records = filtered;
        }
        if (recentCount != null) recentCount.setText(records.length() + "");
        if (recentFilterButton != null) {
            recentFilterButton.setText(recentGroupLabel(recentFilter) + " ▾");
            recentFilterButton.setContentDescription(L10n.tr("分组") + " · " + recentGroupLabel(recentFilter));
        }
        recentGrid.removeAllViews();
        previewCards.clear();
        if (records.length() == 0) {
            TextView empty = text(L10n.isEnglish()
                    ? "Recent connections will appear here."
                    : "Aquí aparecerán tus últimas conexiones.", 13, false);
            empty.setGravity(Gravity.CENTER);
            empty.setTextColor(SECONDARY);
            recentGrid.addView(empty, ui.size(-1, 64));
            return;
        }
        for (int i = 0; i < records.length(); i++) {
            if (i > 0) ui.divider(recentGrid);
            recentGrid.addView(recentCard(records.optJSONObject(i)));
        }
    }
    private String recentGroupLabel(String filter) {
        if (filter == null) return L10n.tr("全部设备");
        return filter.isEmpty() ? L10n.tr("未分组") : filter;
    }
    private void showRecentFilter() {
        String server = serverKey();
        List<String> filters = new ArrayList<>();
        filters.add(null);
        filters.add("");
        String[] groups = RecentConnections.availableGroups(history.list(server)).toArray(new String[0]);
        java.util.Collections.addAll(filters, groups);
        String[] labels = new String[filters.size()];
        for (int i = 0; i < labels.length; i++) labels[i] = recentGroupLabel(filters.get(i));
        AlertDialog.Builder picker = new AlertDialog.Builder(this).setTitle(L10n.tr("分组"))
            .setSingleChoiceItems(labels, filters.indexOf(recentFilter), (dialog, index) -> {
                if (!server.equals(serverKey())) return;
                recentFilter = filters.get(index);
                dialog.dismiss();
                renderRecentConnections();
            });
        if (groups.length > 0) {
            picker.setNeutralButton(L10n.tr("删除分组"), (dialog, which) ->
                new AlertDialog.Builder(this).setTitle(L10n.tr("删除分组"))
                    .setItems(groups, (list, index) -> confirmDeleteGroup(server, groups[index]))
                    .setNegativeButton(L10n.tr("取消"), null).show());
        }
        picker.show();
    }
    private void confirmDeleteGroup(String server, String group) {
        new AlertDialog.Builder(this).setTitle(group).setMessage(L10n.tr("组内设备和连接记录将保留。"))
            .setNegativeButton(L10n.tr("取消"), null)
            .setPositiveButton(L10n.tr("删除分组"), (dialog, which) -> {
                if (!server.equals(serverKey())) return;
                if (!history.deleteGroup(server, group)) toast(L10n.tr("保存失败，请重试"));
                renderRecentConnections();
            }).show();
    }
    private View recentCard(JSONObject item){
        if (item == null) return new View(this);
        String id = item.optString("id");
        String server = serverKey();
        String title = RecentConnections.displayName(item);
        boolean online = recentPresence.isOnline(id, android.os.SystemClock.elapsedRealtime());
        Runnable actions = () -> showRecentActions(server, item);

        LinearLayout r = row();
        r.setPadding(dp(14), dp(12), dp(8), dp(12));
        r.setBackgroundColor(Color.WHITE);

        // Rounded monitor avatar with green online dot (TeamViewer screenshot #2 style)
        FrameLayout avatar = new FrameLayout(this);
        avatar.setBackground(ui.background(online ? 0xFFE6F6EC : 0xFFF1F5F9, 20));
        avatar.addView(ui.icon("display", online ? GREEN : SECONDARY),
                new FrameLayout.LayoutParams(dp(20), dp(20), Gravity.CENTER));
        if (online) {
            View dot = new View(this);
            GradientDrawable dg = ui.background(GREEN, 5);
            dg.setStroke(dp(1.5f), Color.WHITE);
            dot.setBackground(dg);
            avatar.addView(dot, new FrameLayout.LayoutParams(dp(10), dp(10), Gravity.BOTTOM | Gravity.END));
        }
        r.addView(avatar, ui.size(38, 38));
        r.addView(new View(this), ui.size(12, 1));

        LinearLayout info = column();
        TextView name = text(title, 15, false);
        name.setTextColor(INK);
        name.setSingleLine(true);
        name.setEllipsize(TextUtils.TruncateAt.END);
        info.addView(name);
        TextView detail = text((id.contains(":") ? id : formatId(id)) + (online ? " · En línea" : ""), 11, false);
        detail.setTextColor(online ? GREEN : SECONDARY);
        detail.setSingleLine(true);
        info.addView(detail);
        r.addView(info, new LinearLayout.LayoutParams(0, -2, 1));

        FrameLayout go = new FrameLayout(this);
        go.addView(ui.icon("swap", BLUE), new FrameLayout.LayoutParams(dp(20), dp(20), Gravity.CENTER));
        go.setClickable(true);
        go.setFocusable(true);
        go.setOnClickListener(v -> promptConnection(id));
        r.addView(go, ui.size(38, 38));

        FrameLayout more = new FrameLayout(this);
        more.addView(ui.icon("dots", SECONDARY), new FrameLayout.LayoutParams(dp(18), dp(18), Gravity.CENTER));
        more.setContentDescription(L10n.tr("更多操作"));
        more.setClickable(true);
        more.setFocusable(true);
        more.setOnClickListener(v -> actions.run());
        r.addView(more, ui.size(34, 38));

        r.setClickable(true);
        r.setFocusable(true);
        r.setOnClickListener(v -> promptConnection(id));
        r.setOnLongClickListener(v -> { actions.run(); return true; });
        return r;
    }
    private void showRecentActions(String server, JSONObject item) {
        String id = item.optString("id");
        String[] actions = {L10n.tr("连接"), L10n.tr("修改名称"), L10n.tr("修改分组"), L10n.tr("删除记录")};
        new AlertDialog.Builder(this).setTitle(RecentConnections.displayName(item)).setItems(actions, (dialog, index) -> {
            switch (index) {
                case 0: promptConnection(id); break;
                case 1: editRecentDevice(server, item, false); break;
                case 2: editRecentDevice(server, item, true); break;
                case 3: history.delete(server, id); home(""); break;
            }
        }).show();
    }
    private void editRecentDevice(String server, JSONObject item, boolean editGroups) {
        String id = item.optString("id");
        String title = RecentConnections.displayName(item);
        LinearLayout fields = column();
        fields.setPadding(dp(22), dp(12), dp(22), 0);
        fields.addView(text(editGroups ? title + " · ID " + id : "ID " + id, 13, false));
        EditText input = field(editGroups ? L10n.tr("新建分组（可选）") : item.optString("name", id), InputType.TYPE_CLASS_TEXT);
        Set<String> selected = RecentConnections.groups(item);
        if (editGroups) {
            addGroupChoices(fields, input, selected, RecentConnections.availableGroups(history.list(server)));
        } else {
            input.setText(title);
            input.setSelectAllOnFocus(true);
        }
        fields.addView(input, ui.size(-1, 48));
        ScrollView scroll = new ScrollView(this);
        scroll.addView(fields);
        new AlertDialog.Builder(this).setTitle(editGroups ? L10n.tr("修改分组") : L10n.tr("修改名称"))
            .setView(scroll).setNegativeButton(L10n.tr("取消"), null)
            .setPositiveButton(L10n.tr("保存"), (dialog, which) -> {
                String value = input.getText().toString().trim();
                if (editGroups) {
                    if (!value.isEmpty()) selected.add(value);
                    history.edit(server, id, null, selected);
                } else {
                    history.edit(server, id, value, null);
                }
                renderRecentConnections();
            }).show();
    }
    private void addGroupChoices(LinearLayout fields, EditText input, Set<String> selected, Set<String> groups) {
        CheckBox ungrouped = new CheckBox(this);
        ungrouped.setText(L10n.tr("未分组"));
        fields.addView(ungrouped);
        Runnable updateUngrouped = () -> ungrouped.setChecked(selected.isEmpty() && input.getText().toString().trim().isEmpty());
        List<CheckBox> choices = new ArrayList<>();
        for (String group : groups) {
            CheckBox choice = new CheckBox(this);
            choice.setText(group);
            choice.setChecked(selected.contains(group));
            choice.setOnClickListener(v -> {
                if (choice.isChecked()) selected.add(group);
                else selected.remove(group);
                updateUngrouped.run();
            });
            fields.addView(choice);
            choices.add(choice);
        }
        ungrouped.setOnClickListener(v -> {
            selected.clear();
            for (CheckBox choice : choices) choice.setChecked(false);
            input.setText("");
            updateUngrouped.run();
        });
        input.addTextChangedListener(new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            public void onTextChanged(CharSequence s, int start, int before, int count) { updateUngrouped.run(); }
            public void afterTextChanged(Editable s) {}
        });
        updateUngrouped.run();
    }
    private void promptConnection(String id){
        if (session != null || (passwordDialog != null && passwordDialog.isShowing()) ||
                (privacyDialog != null && privacyDialog.isShowing())) return;
        hideKeyboard();
        final String target = id.matches("[0-9]{9}") ? id : NativeSession.directEndpoint(id);
        if (target.isEmpty()) { remote.setError(L10n.tr("请输入设备 ID、IP 或域名")); remote.requestFocus(); return; }
        if (!target.equals(id())) remote.setText(formatId(target));
        if(!preferences.getBoolean("networkConsent",false)){consent(()->connectOrPrompt(target));return;}connectOrPrompt(target);
    }
    private void connectOrPrompt(String id){
        expectedHostKey=history.fingerprint(serverKey(),id);
        String stored;
        try{stored=history.password(serverKey(),id);}catch(Exception error){passwordSheet(id,L10n.tr("已保存密码无法读取，请重新输入"),true);return;}
        if(!stored.isEmpty()){rememberPassword=true;begin(id,stored,true);return;}
        boolean remember=history.remembersPassword(serverKey(),id);
        passwordSheet(id,remember?L10n.tr("已保存的密码未能保留，请重新输入一次"):"",remember);
    }
    private void consent(Runnable accepted){
        if(privacyDialog!=null&&privacyDialog.isShowing())return;
        Dialog dialog=new PrivacyConsentDialog(this,ui,()->{
            preferences.edit().putBoolean("networkConsent",true).apply();appUpdates.setEnabled(foreground);renderSignaling();ensureSignaling();accepted.run();
        });
        privacyDialog=dialog;dialog.setOnDismissListener(d->{if(privacyDialog==dialog)privacyDialog=null;});dialog.show();
    }
    private void passwordSheet(String id,String error,boolean rememberDefault){
        Dialog dialog=new Dialog(this);passwordDialog=dialog;LinearLayout sheet=column();sheet.setPadding(dp(22),dp(10),dp(22),dp(22));sheet.setBackground(ui.background(BACKGROUND,24));
        View handle=new View(this);handle.setBackground(ui.background(0xFFC6C6CB,3));LinearLayout.LayoutParams hp=ui.size(36,5);hp.gravity=Gravity.CENTER;sheet.addView(handle,hp);ui.gap(sheet,20);
        LinearLayout header=row(),titles=column();titles.addView(text(L10n.tr("连接远程桌面"),22,true));ui.gap(titles,5);TextView subtitle=text(id.contains(":") ? id : L10n.format("对端 ID  {0}",id),15,false);subtitle.setTextColor(SECONDARY);titles.addView(subtitle);header.addView(titles,new LinearLayout.LayoutParams(0,-2,1));header.addView(ui.iconButton("close",L10n.tr("关闭"),dialog::dismiss),ui.size(36,36));sheet.addView(header);ui.gap(sheet,18);
        LinearLayout passwordRow=row();ui.card(passwordRow,10);EditText password=field(L10n.tr(id.contains(":") ? "IP 直连密码" : "访问密码"),InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_PASSWORD);password.setBackgroundColor(Color.TRANSPARENT);passwordRow.addView(password,new LinearLayout.LayoutParams(0,dp(50),1));
        View eye=ui.iconButton("eye",L10n.tr("显示密码"),()->{boolean hidden=password.getTransformationMethod()!=null;password.setTransformationMethod(hidden?null:PasswordTransformationMethod.getInstance());password.setSelection(password.length());});passwordRow.addView(eye,ui.size(44,44));sheet.addView(passwordRow);ui.gap(sheet,18);
        LinearLayout save=row(),saveText=column();saveText.addView(text(L10n.tr("保存密码"),15,true));ui.gap(saveText,3);TextView security=text(L10n.tr("密码将加密保存在本机 Android Keystore 中"),11,false);security.setTextColor(SECONDARY);saveText.addView(security);save.addView(saveText,new LinearLayout.LayoutParams(0,-2,1));Switch remember=new Switch(this);remember.setContentDescription(L10n.tr("保存密码"));save.addView(remember);sheet.addView(save);
        remember.setChecked(rememberDefault);
        ui.gap(sheet,18);TextView connect=ui.primary(L10n.tr("连接"),()->{
            if (!dialog.isShowing() || session != null) return;
            String secret=password.getText().toString();if(secret.isEmpty()||secret.length()>128||secret.contains("@")||(id.contains(":")&&!secret.matches("[a-zA-Z0-9]{6,32}"))){password.setError(L10n.tr("请输入有效访问密码"));return;}
            rememberPassword=remember.isChecked();password.setText("");dialog.dismiss();begin(id,secret);
        });connect.setContentDescription(L10n.tr("确认连接"));sheet.addView(connect,ui.size(-1,48));
        ScrollView scroll=new ScrollView(this);scroll.addView(sheet);
        // This floating dialog uses window-managed IME resizing on all supported APIs.
        @SuppressWarnings("deprecation") int resizeMode=WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE;
        dialog.setContentView(scroll);Window window=dialog.getWindow();if(window!=null){window.setBackgroundDrawableResource(android.R.color.transparent);window.setSoftInputMode(resizeMode);window.setDimAmount(.22f);}dialog.show();sizePasswordDialog();password.requestFocus();if(!error.isEmpty())password.setError(error);
        dialog.setOnDismissListener(d->{password.setText("");if(passwordDialog==dialog)passwordDialog=null;});
    }
    private void sizePasswordDialog(){
        if(passwordDialog==null||passwordDialog.getWindow()==null)return;
        int width=getResources().getConfiguration().screenWidthDp;
        Window window=passwordDialog.getWindow();window.setLayout(width>=600?dp(Math.min(520,width-48)):-1,-2);
        window.setGravity(width>=600?Gravity.CENTER:Gravity.BOTTOM);
    }
    private String expectedHostKey = "";
    private void begin(String id,String secret){begin(id,secret,false);}
    private void begin(String id,String secret,boolean saved){
        if (session != null) return;
        videoWidth=videoHeight=0;enteredPictureInPicture=false;
        pictureInPicture.disconnect();updatePictureInPicture();
        remoteServiceAvailable=false;receivedFile=null;
        resetRemoteVersionCheck();
        sessionDefaults = defaultsForDevice(id);
        resetVideoSettings();
        previewCapture=previews.begin(serverKey(),id);previewCopying=false;previewAttempts=0;
        connectedRemote=id;pendingPassword=rememberPassword?secret:"";ready=false;muted=false;selectedDisplay=0;hostPlatform="";remoteClipboard="";displays=new JSONArray();preferences.edit().putString("lastRemote",id).apply();
        if (!id.contains(":")) {
            ensureSignaling();
            if(signaling==null){pendingPassword="";toast(L10n.tr("请先完成联网授权"));return;}
        }
        session=new NativeSession(this,host,port,id,secret,this);
        session.expectedKey=expectedHostKey;session.savedCredential=saved;
        showProgress();
        session.start();
        if(signalState==1)session.connectAs(localIdentity);
    }
    private void showProgress(){
        Dialog dialog=new Dialog(this);progressDialog=dialog;LinearLayout card=column();ui.card(card,24);card.setGravity(Gravity.CENTER_HORIZONTAL);LinearLayout body=column();body.setGravity(Gravity.CENTER);body.setPadding(dp(26),dp(24),dp(26),dp(20));
        ProgressBar spinner=new ProgressBar(this);spinner.setIndeterminateTintList(ColorStateList.valueOf(BLUE));body.addView(spinner,ui.size(34,34));ui.gap(body,14);TextView title=text(L10n.tr("正在连接"),20,true);title.setGravity(Gravity.CENTER);body.addView(title);ui.gap(body,6);status=text(L10n.tr(connectedRemote.contains(":") ? "正在建立安全连接…" : "正在连接信令服务器…"),14,false);status.setGravity(Gravity.CENTER);status.setTextColor(SECONDARY);status.setMinHeight(dp(36));body.addView(status);card.addView(body,ui.size(-1,-2));ui.divider(card);card.addView(ui.action(L10n.tr("取消连接"),RED,()->end("")),ui.size(-1,46));
        dialog.setContentView(card);dialog.setCanceledOnTouchOutside(false);dialog.setOnCancelListener(d->end(""));Window w=dialog.getWindow();if(w!=null){w.setBackgroundDrawableResource(android.R.color.transparent);w.setDimAmount(.08f);}dialog.show();if(w!=null)w.setLayout(dp(292),-2);
    }
    private void applySessionOrientation() {
        RemoteOrientation.apply(this, RemoteOrientation.enabled(sessionDefaults, preferences),
                !isTablet() && !isInMultiWindowMode());
    }

    private void sessionScreen(){
        installRoot("session",true);
        applySessionOrientation();
        video=new RemoteVideoView(this,session);
        updateCursorDesktopSize();
        video.setCursor(session.cursorShape, session.cursorBitmap);
        video.setSessionGestureExclusion(!isInMultiWindowMode() && !isInPictureInPictureMode());
        video.setRelative(sessionDefaults.getBoolean("relativeMouse",true));
        video.setMouseBarFollowsPointer(sessionDefaults.getBoolean(MOUSE_BAR_FOLLOWS_POINTER, false));
        video.setFixedPicture(sessionDefaults.getBoolean(FIXED_PICTURE, false));
        VirtualMousePreference virtualMousePreference = new VirtualMousePreference(sessionDefaults);
        // Video, cursor and touch input must share the area inside system bars
        // and display cutouts; fitting to the outer canvas hides image edges.
        safeArea.addView(video,0,new FrameLayout.LayoutParams(-1,-1));
        controls=new SessionControls(this,ui,video::setKeyboardInset,new SessionControls.Actions(){
            public void disconnect(){confirmDisconnect();}public void display(){selectDisplay();}public void clipboard(){MainActivity.this.clipboard();}
            public void sendFile(){chooseFile();}public void saveFile(){saveReceivedFile();}public void secureAttention(){MainActivity.this.secureAttention();}
            public boolean layoutTextEnabled(){return useLayoutText() && !physicalKeyboard.hasShortcutModifier();}
            public void releasePhysicalKeys(){ releaseKeys(); }
            public void togglePrivacy(){if(ready&&session!=null)session.togglePrivacy();}
            public void key(int code){sendKeyChord(code);}
            public boolean textEdit(int count,String value){return sendTextEdit(count,value);}
            public void chord(int code,int[] modifiers){sendKeyChord(code,modifiers);}public void shortcut(int code){MainActivity.this.shortcut(code);}public void text(String value){sendText(value);}
            public void mute(){muted=!muted;if(session!=null)session.control(2,muted?0:1);controls.setMuted(muted);}
            public void mouse(){boolean relative=!sessionDefaults.getBoolean("relativeMouse",true);sessionDefaults.edit().putBoolean("relativeMouse",relative).apply();video.setRelative(relative);controls.setRelative(relative);}
            public void virtualMouse(){controls.setVirtualMouseVisible(virtualMousePreference.toggle());}
            public boolean autoRotate() { return RemoteOrientation.enabled(sessionDefaults, preferences); }
            public void setAutoRotate(boolean enabled) {
                sessionDefaults.edit().putBoolean(RemoteOrientation.AUTO_ROTATE, enabled).apply();
                applySessionOrientation();
            }
            public void displayResolution(RemoteDisplayResolutions.Mode mode){updateDisplayResolution(mode);}
            public void videoSettings(int field, int value) {
                RemoteVideoSettings.Values old = MainActivity.this.videoSettings.selection;
                RemoteVideoSettings.Values requested = new RemoteVideoSettings.Values(
                        field == 0 ? value : old.quality, field == 1 ? value : old.frameRate,
                        field == 2 ? value : old.preference);
                int saveFields = field == 0 ? RemoteVideoSettings.SAVE_QUALITY
                        : field == 1 ? RemoteVideoSettings.SAVE_FRAME_RATE : RemoteVideoSettings.SAVE_PREFERENCE;
                updateVideoSettings(requested, saveFields);
            }
            public void retryVideoSettings() {
                if (videoSettings.failed) updateVideoSettings(videoSettings.lastRequested, videoSettings.lastSaveFields);
            }
        });controls.setHostPlatform(hostPlatform);controls.setRelative(sessionDefaults.getBoolean("relativeMouse",true));controls.setMuted(muted);controls.videoSettings(videoSettings);controls.displayResolutions(displayResolutions,selectedDisplay);root.addView(controls,new LinearLayout.LayoutParams(-1,-1));getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        controls.setVirtualMouseVisible(virtualMousePreference.visible());
        controls.attachGamePad(session,video,sessionDefaults);
        video.videoBottomChanged = controls::videoBottomChanged;
        controls.attachMouseBar(safeArea,safeArea.indexOfChild(root),new VirtualMouseBar(ui,video.mouseInput));
        privacyChanged();
        video.remoteFocusChanged = () -> {
            physicalKeyboard.resetTextContext();
            if (controls != null) controls.resetKeyboardContext();
        };
        controls.requestApplyInsets();
        video.addOnLayoutChangeListener((view,left,top,right,bottom,oldLeft,oldTop,oldRight,oldBottom)->{
            if(!pictureInPictureUi&&!isInPictureInPictureMode())updatePictureInPicture();
        });
        pictureInPicture.connected();updatePictureInPicture();
        syncKeyboardCapture();
    }
    private void confirmDisconnect(){disconnectDialog=new AlertDialog.Builder(this).setTitle(L10n.tr("断开远程连接？")).setMessage(L10n.tr("断开后将返回首页")).setNegativeButton(L10n.tr("取消"),null).setPositiveButton(L10n.tr("断开连接"),(d,w)->end("")).show();}
    private void end(String reason){
        releaseKeys();
        dismissPrivacyUnlockDialog();
        if(backgroundSession!=null){BackgroundSession retained=backgroundSession;backgroundSession=null;retained.detach(this);retained.finish(reason);}
        boolean closeWindow=isInPictureInPictureMode();
        pictureInPicture.disconnect();updatePictureInPicture();
        if(controls!=null)controls.cancelMouseInput();if(video!=null)video.releaseMouse();
        mainHandler.removeCallbacks(documentTimeout);documentSession=null;documentToSave=null;receivedFile=null;remoteServiceAvailable=false;
        resetRemoteVersionCheck();
        sessionDefaults = preferences;
        resetVideoSettings();
        previewCapture=null;previewCopying=false;
        if(progressDialog!=null){progressDialog.dismiss();progressDialog=null;}
        if(session!=null){session.close();session=null;}
        if(!foreground)stopSignaling();
        pendingPassword="";remoteClipboard="";hostPlatform="";displays=new JSONArray();ready=false;video=null;controls=null;getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if(closeWindow){finish();return;}
        home(reason);
        appUpdates.checkNow();
    }
    private SharedPreferences defaultsForDevice(String id) {
        SharedPreferences profile = history.deviceProfile(serverKey(), id);
        return profile.getBoolean("enabled", false) ? profile : preferences;
    }

    private void showProfileSelector(LinearLayout content, JSONObject device) {
        JSONArray recent = history.list(serverKey());
        if (recent.length() == 0) return;
        LinearLayout section = section(content, L10n.tr("会话设置"));
        String global = L10n.tr("全局默认设置");
        String label = device == null ? global : RecentConnections.displayName(device);
        section.addView(ui.action(label, BLUE, () -> {
            List<String> labels = new ArrayList<>();
            List<JSONObject> devices = new ArrayList<>();
            labels.add(global);
            devices.add(null);
            for (int index = 0; index < recent.length(); index++) {
                JSONObject item = recent.optJSONObject(index);
                if (item == null || item.optString("id").isEmpty()) continue;
                String id = item.optString("id"), name = RecentConnections.displayName(item);
                labels.add(name.equals(id) ? id : name + " · " + id);
                devices.add(item);
            }
            new AlertDialog.Builder(this).setTitle(L10n.tr("会话设置"))
                    .setItems(labels.toArray(new String[0]), (dialog, index) -> {
                        if (index == 0) settings(); else deviceSettings(devices.get(index));
                    }).show();
        }));
    }

    private void deviceSettings(JSONObject device) {
        LinearLayout content = formPage("device-settings", L10n.tr("会话设置"), this::settings);
        showProfileSelector(content, device);
        SharedPreferences profile = history.deviceProfile(serverKey(), device.optString("id"));
        Switch custom = new Switch(this);
        custom.setText(L10n.tr("使用设备专属设置"));
        custom.setChecked(profile.getBoolean("enabled", false));
        section(content, "").addView(custom);
        if (custom.isChecked()) sessionSettings(content, profile);
        custom.setOnCheckedChangeListener((button, enabled) -> {
            SharedPreferences.Editor edit = profile.edit().clear();
            if (enabled) {
                edit.putBoolean("enabled", true);
                edit.putBoolean(RemoteOrientation.AUTO_ROTATE, RemoteOrientation.enabled(preferences, preferences));
                for (String key : new String[]{"relativeMouse", VirtualMousePreference.KEY, MOUSE_BAR_FOLLOWS_POINTER,
                        "gameMode", "nativeTouch", FIXED_PICTURE}) {
                    if (preferences.contains(key)) edit.putBoolean(key, preferences.getBoolean(key, false));
                }
                for (String key : new String[]{"videoPreference", RemoteVideoSettings.DEFAULT_QUALITY,
                        RemoteVideoSettings.DEFAULT_FRAME_RATE}) {
                    if (preferences.contains(key)) edit.putInt(key, preferences.getInt(key, 0));
                }
            }
            edit.apply();
            deviceSettings(device);
        });
    }

    private void addModeSwitch(LinearLayout section, String label, SharedPreferences defaults, String key, boolean defaultValue) {
        Switch toggle = new Switch(this);
        toggle.setText(label);
        toggle.setChecked(defaults.getBoolean(key, defaultValue));
        toggle.setOnCheckedChangeListener((button, checked) -> defaults.edit().putBoolean(key, checked).apply());
        section.addView(toggle, ui.size(-1, 44));
    }

    private void sessionSettings(LinearLayout content, SharedPreferences defaults) {
        VirtualMousePreference virtualMousePreference = new VirtualMousePreference(defaults);
        LinearLayout mouse=section(content,L10n.tr("鼠标控制"),MobileUi.SETTINGS_CARD_RADIUS);mouse.setPadding(dp(12),dp(12),dp(12),dp(12));boolean relative=defaults.getBoolean("relativeMouse",true);
        mouse.addView(text(L10n.tr("控制模式"),14,false));
        ui.gap(mouse,5);
        mouse.addView(segments(new String[]{L10n.tr("相对位置"),L10n.tr("绝对位置")},relative?0:1,true,index->defaults.edit().putBoolean("relativeMouse",index==0).apply()));
        ui.gap(mouse,12);
        mouse.addView(text(L10n.tr("虚拟鼠标"),14,false));
        ui.gap(mouse,5);
        mouse.addView(segments(new String[]{L10n.tr("显示"),L10n.tr("隐藏")},virtualMousePreference.visible()?0:1,true,
                index->virtualMousePreference.setVisible(index==0)));
        addModeSwitch(mouse, L10n.tr("虚拟鼠标按键跟随指针"), defaults, MOUSE_BAR_FOLLOWS_POINTER, false);
        addModeSwitch(mouse, L10n.tr("游戏模式"), defaults, "gameMode", false);
        addModeSwitch(mouse, L10n.tr("原生触控"), defaults, "nativeTouch", false);
        LinearLayout panning = section(content, L10n.tr("光标贴边时画面行为"), MobileUi.SETTINGS_CARD_RADIUS,
                L10n.tr("放大后可用三指拖动画面。"));
        panning.setPadding(dp(12), dp(12), dp(12), dp(12));
        SegmentedControl edgeMode = segments(new String[]{L10n.tr("自动平移"), L10n.tr("保持原位")},
                defaults.getBoolean(FIXED_PICTURE, false) ? 1 : 0, true,
                index -> defaults.edit().putBoolean(FIXED_PICTURE, index == 1).apply());
        edgeMode.enableSliding();
        panning.addView(edgeMode);
        LinearLayout picture=section(content,L10n.tr("画面偏好"),MobileUi.SETTINGS_CARD_RADIUS);picture.setPadding(dp(12),dp(12),dp(12),dp(12));int preference=Math.max(0,Math.min(2,defaults.getInt("videoPreference",1)));
        picture.addView(text(L10n.tr("偏好模式"),14,false));
        picture.addView(segments(RemoteVideoSettings.preferences(),preference,true,index->defaults.edit().putInt("videoPreference",index).apply()));
        ui.gap(picture, 12);
        picture.addView(text(L10n.tr("画面质量"), 14, false));
        RemoteVideoSettings videoDefaults = loadVideoDefaults(defaults);
        String[] qualities = {L10n.tr("低"), L10n.tr("中"), L10n.tr("高")};
        int recommended = videoDefaults.recommendedQuality;
        qualities[recommended] = L10n.format("{0}（推荐）", qualities[recommended]);
        SegmentedControl qualityPicker = segments(qualities, videoDefaults.selection.quality, true,
                index -> defaults.edit().putInt(RemoteVideoSettings.DEFAULT_QUALITY, index).apply());
        TextView recommendedChoice = (TextView) qualityPicker.getChildAt(recommended);
        recommendedChoice.setSingleLine(false);
        recommendedChoice.setMaxLines(2);
        picture.addView(qualityPicker);
        ui.gap(picture, 12);
        picture.addView(text(L10n.tr("画面采集帧率"), 14, false));
        List<Integer> rates = Arrays.asList(30, 60, 120, 144);
        picture.addView(segments(new String[]{"30 fps", "60 fps", "120 fps", "144 fps"},
                rates.indexOf(videoDefaults.selection.frameRate), true,
                index -> defaults.edit().putInt(RemoteVideoSettings.DEFAULT_FRAME_RATE, rates.get(index)).apply()));
        ui.gap(content, 28);
        LinearLayout direction = section(content, L10n.tr("屏幕方向"), MobileUi.SETTINGS_CARD_RADIUS);
        Switch autoRotate = new Switch(this);
        autoRotate.setText(L10n.tr("自动旋转屏幕"));
        autoRotate.setPadding(dp(16), dp(8), dp(16), dp(8));
        autoRotate.setTooltipText(L10n.tr("手机全屏会话中，开启后跟随手机方向，关闭后保持横屏。"));
        autoRotate.setChecked(RemoteOrientation.enabled(defaults, preferences));
        autoRotate.setOnCheckedChangeListener((button, checked) ->
                defaults.edit().putBoolean(RemoteOrientation.AUTO_ROTATE, checked).apply());
        direction.addView(autoRotate, ui.size(-1, 48));
        ui.gap(content, 28);
    }

    private void settings(){
        LinearLayout content=formPage("settings",L10n.tr("设置"),()->home(""));
        showProfileSelector(content, null);
        sessionSettings(content, preferences);
        LinearLayout background = section(content, "", MobileUi.SETTINGS_CARD_RADIUS);
        preferenceSwitch(background, L10n.tr("切换应用时进入画中画"), AUTO_PICTURE_IN_PICTURE, true,
                checked -> updatePictureInPicture());
        ui.gap(content, 28);
        LinearLayout hardwareKeys = section(content, L10n.tr("实体按键替代"), MobileUi.SETTINGS_CARD_RADIUS);
        preferenceSwitch(hardwareKeys, L10n.tr("右 Ctrl → 远端 Win"), RIGHT_CTRL_AS_WIN, false, physicalKeyboard::setRightCtrlAsWin);
        ui.divider(hardwareKeys);
        preferenceSwitch(hardwareKeys, L10n.tr("Alt+Caps Lock → 远端 Alt+Tab"), ALT_CAPS_AS_ALT_TAB, false, physicalKeyboard::setAltCapsAsAltTab);
        footer(content, L10n.tr("仅在前台远控时替代应用收到的实体按键，不拦截系统保留键。本机 Caps Lock 状态仍可能改变。"));
        ui.gap(content, 12);
        serverSettings(content);
        identitySummary=text("",12,false);identitySummary.setTextColor(SECONDARY);identitySummary.setGravity(Gravity.CENTER);identitySummary.setPadding(dp(16),dp(12),dp(16),0);identitySummary.setTextIsSelectable(true);content.addView(identitySummary);renderSignaling();
        TextView accessHint = text(L10n.tr("本设备仅作为控制端使用，无访问密码"), 12, false);
        accessHint.setTextColor(SECONDARY);
        accessHint.setGravity(Gravity.CENTER);
        accessHint.setPadding(dp(16), dp(4), dp(16), dp(16));
        content.addView(accessHint);
        LinearLayout trust=section(content,L10n.tr("本机配对信息"),MobileUi.SETTINGS_CARD_RADIUS);
        link(trust,L10n.tr("查看指纹"),"",this::showPairingInfo);ui.gap(content,28);
        LinearLayout privacy=section(content,L10n.tr("隐私"),MobileUi.SETTINGS_CARD_RADIUS);link(privacy,L10n.tr("隐私与授权"),preferences.getBoolean("networkConsent",false)?L10n.tr("已授权"):L10n.tr("未授权"),this::privacyPage);ui.divider(privacy);
        LinearLayout preview=row();preview.setPadding(dp(16),dp(10),dp(16),dp(10));preview.addView(text(L10n.tr("保存远程画面预览"),16,false),new LinearLayout.LayoutParams(0,-2,1));previewSwitch=new Switch(this);previewSwitch.setContentDescription(L10n.tr("保存远程画面预览"));preview.addView(previewSwitch);privacy.addView(preview);
        previewSwitch.setOnCheckedChangeListener((button,checked)->{if(updatingPreviewSwitch)return;if(checked){renderPreviews();confirmPreviewSaving();}else previews.setEnabled(false);});
        ui.divider(privacy);clearPreviewsButton=ui.action(L10n.tr("清除预览图"),RED,this::confirmClearPreviews);clearPreviewsButton.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);clearPreviewsButton.setTypeface(Typeface.DEFAULT);clearPreviewsButton.setPadding(dp(16),0,dp(16),0);privacy.addView(clearPreviewsButton,ui.size(-1,48));
        previewCleanupError=text("",12,false);previewCleanupError.setTextColor(RED);previewCleanupError.setPadding(dp(16),dp(8),dp(16),dp(12));privacy.addView(previewCleanupError);renderPreviews();
        ui.gap(content,28);LinearLayout about=section(content,"",MobileUi.SETTINGS_CARD_RADIUS);LinearLayout aboutLink=link(about,L10n.tr("关于"),L10n.tr("新版本"),this::about);aboutUpdateRow=aboutLink;
        aboutUpdateLabel=(TextView)aboutLink.getChildAt(1);aboutUpdateLabel.setPadding(0,0,dp(8),0);
        aboutUpdateDot=updateDot();LinearLayout.LayoutParams dotPosition=new LinearLayout.LayoutParams(dp(8),dp(8));dotPosition.setMarginEnd(dp(8));aboutLink.addView(aboutUpdateDot,2,dotPosition);renderAppUpdates();
    }
    private EditText serverField(LinearLayout parent, String title, String hint, int inputType) {
        TextView label = text(title, 14, false);
        parent.addView(label);
        ui.gap(parent, 6);
        EditText input = field(hint, inputType);
        input.setId(View.generateViewId());
        label.setLabelFor(input.getId());
        input.setContentDescription(title);
        input.setPaddingRelative(dp(14), dp(8), dp(14), dp(8));
        input.setMinHeight(dp(48));
        parent.addView(input, ui.size(-1, -2));
        return input;
    }

    private void serverSettings(LinearLayout content) {
        boolean custom = !host.equals("remoto.torobyte.com") || port != 9099;
        LinearLayout card = section(content, "", MobileUi.SETTINGS_CARD_RADIUS);
        String title = L10n.tr("服务器");
        LinearLayout header = linkRow(card, title, custom ? L10n.tr("自定义") : L10n.tr("默认"));
        TextView detail = (TextView) header.getChildAt(1);
        TextView arrow = (TextView) header.getChildAt(2);
        arrow.setText("›");
        arrow.setGravity(Gravity.CENTER);
        arrow.setMinWidth(dp(16));

        LinearLayout fields = column();
        fields.setVisibility(View.GONE);
        card.addView(fields);
        ui.divider(fields);
        LinearLayout form = column();
        form.setPaddingRelative(dp(16), 0, dp(16), dp(12));
        fields.addView(form);
        Switch toggle = new Switch(this);
        toggle.setText(L10n.tr("使用自定义服务器"));
        toggle.setTextSize(16);
        toggle.setTextColor(INK);
        toggle.setSwitchPadding(dp(12));
        toggle.setMinimumHeight(dp(48));
        toggle.setChecked(custom);
        form.addView(toggle, ui.size(-1, -2));

        LinearLayout endpoint = column();
        form.addView(endpoint);
        int addressType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI;
        EditText address = serverField(endpoint, L10n.tr("服务器地址"), "server.example.com", addressType);
        address.setText(custom ? host : "");
        ui.gap(endpoint, 12);
        EditText number = serverField(endpoint, L10n.tr("服务器端口"), "", InputType.TYPE_CLASS_NUMBER);
        number.setText(custom ? String.valueOf(port) : "");
        ui.gap(endpoint, 12);
        endpoint.setVisibility(custom ? View.VISIBLE : View.GONE);
        toggle.setOnCheckedChangeListener((button, checked) -> {
            endpoint.setVisibility(checked ? View.VISIBLE : View.GONE);
            String value = checked ? L10n.tr("自定义") : L10n.tr("默认");
            detail.setText(value);
            header.setContentDescription(title + "，" + value);
        });

        EditText proxy = serverField(form, L10n.tr("HTTP 代理"), "proxy:8080", addressType);
        proxy.setText(preferences.getString(NativeSession.PROXY_PREFERENCE, ""));
        ui.gap(form, 6);
        TextView hint = text(L10n.tr("留空时直接连接。"), 13, false);
        hint.setTextColor(SECONDARY);
        form.addView(hint);

        Runnable saveAndCollapse = () -> {
            if (!saveNetworkSettings(toggle.isChecked(), address, number, proxy)) return;
            hideKeyboard();
            fields.setVisibility(View.GONE);
            arrow.setRotation(0);
            boolean savedCustom = !host.equals("remoto.torobyte.com") || port != 9099;
            toggle.setChecked(savedCustom);
            address.setText(savedCustom ? host : "");
            number.setText(savedCustom ? String.valueOf(port) : "");
            proxy.setText(preferences.getString(NativeSession.PROXY_PREFERENCE, ""));
        };
        ui.divider(fields);
        fields.addView(ui.action(L10n.tr("完成"), BLUE, saveAndCollapse));
        header.setOnClickListener(v -> {
            if (fields.getVisibility() == View.VISIBLE) saveAndCollapse.run();
            else {
                fields.setVisibility(View.VISIBLE);
                arrow.setRotation(90);
            }
        });
        backAction = () -> {
            if (fields.getVisibility() != View.VISIBLE || saveNetworkSettings(toggle.isChecked(), address, number, proxy)) {
                hideKeyboard();
                home("");
            }
        };
    }
    private void preferenceSwitch(LinearLayout card, String label, String preference, boolean defaultValue,
                                  java.util.function.Consumer<Boolean> update) {
        LinearLayout item = row();
        item.setGravity(Gravity.CENTER_VERTICAL);
        item.setPadding(dp(16), dp(10), dp(16), dp(10));
        item.addView(text(label, 16, false), new LinearLayout.LayoutParams(0, -2, 1));
        Switch toggle = new Switch(this);
        toggle.setContentDescription(label);
        toggle.setChecked(preferences.getBoolean(preference, defaultValue));
        toggle.setOnCheckedChangeListener((button, checked) -> {
            preferences.edit().putBoolean(preference, checked).apply();
            update.accept(checked);
        });
        item.addView(toggle);
        card.addView(item);
    }
    private void showPairingInfo(){
        NativeSession.pairingInfo(this,localIdentity,info->{
            if(isFinishing()||isDestroyed()||!page.equals("settings"))return;
            if(info==null){toast(L10n.tr("安全存储不可用，请解锁设备后重试"));return;}
            TextView fingerprint=text(info.optString("fingerprint").replaceAll("(.{4})(?!$)","$1 "),14,false);
            fingerprint.setTypeface(android.graphics.Typeface.MONOSPACE);fingerprint.setTextIsSelectable(true);fingerprint.setPadding(dp(24),dp(16),dp(24),dp(16));
            new AlertDialog.Builder(this).setTitle(L10n.tr("本机配对信息"))
                .setMessage(L10n.tr("将配对信息添加到被控端的可信设备列表，并核对指纹。"))
                .setView(fingerprint).setNegativeButton(L10n.tr("取消"),null)
                .setPositiveButton(L10n.tr("复制配对信息"),(dialog,which)->{
                    try{((ClipboardManager)getSystemService(CLIPBOARD_SERVICE)).setPrimaryClip(ClipData.newPlainText("CrossDesk",info.getString("pairing")));toast(L10n.tr("配对信息已复制。"));}
                    catch(Exception error){toast(L10n.tr("无法复制配对信息，请重试。"));}
                }).show();
        });
    }
    private void confirmPreviewSaving(){
        previewDialog=new AlertDialog.Builder(this).setTitle(L10n.tr("保存远程画面预览？"))
            .setMessage(L10n.tr("预览可能包含远程电脑上的个人或工作信息。开启后，每次连接会自动将一张画面保存在本机并显示在最近连接中。你可以随时关闭并清除。"))
            .setNegativeButton(L10n.tr("取消"),null).setPositiveButton(L10n.tr("开启保存"),(d,w)->previews.setEnabled(true)).show();
        previewDialog.setOnDismissListener(d->{previewDialog=null;renderPreviews();});
    }
    private void confirmClearPreviews(){
        previewDialog=new AlertDialog.Builder(this).setTitle(L10n.tr("清除预览图？"))
            .setMessage(L10n.tr("将删除本机保存的所有远程预览图，保留连接记录和密码。")+(previews.enabled()?L10n.tr("后续连接仍会保存新的预览图。"):""))
            .setNegativeButton(L10n.tr("取消"),null).setPositiveButton(L10n.tr("清除"),(d,w)->previews.clear()).show();
        previewDialog.setOnDismissListener(d->previewDialog=null);
    }
    private void renderPreviews(){
        if(previews==null)return;
        if(!previews.enabled()||previews.cleaning)previewCapture=null;
        if(previewSwitch!=null){updatingPreviewSwitch=true;previewSwitch.setChecked(previews.enabled());previewSwitch.setEnabled(preferences.getBoolean("networkConsent",false)&&!previews.cleaning);updatingPreviewSwitch=false;}
        if(clearPreviewsButton!=null){clearPreviewsButton.setText(previews.cleaning?L10n.tr("正在清除…"):L10n.tr("清除预览图"));clearPreviewsButton.setEnabled(!previews.cleaning);}
        if(previewCleanupError!=null){previewCleanupError.setText(previews.cleanupError);previewCleanupError.setVisibility(previews.cleanupError.isEmpty()?View.GONE:View.VISIBLE);}
        for(Runnable card:previewCards)card.run();
    }
    private void capturePreviewIfNeeded(){
        if(!ready||video==null||previewCapture==null||previewCopying||!previews.current(previewCapture))return;
        if(!history.contains(serverKey(),connectedRemote)){previewCapture=null;return;}
        RemotePreviewStore.Capture capture=previewCapture;NativeSession source=session;previewCopying=true;
        video.capturePreview(bitmap->{
            if(session!=source||previewCapture!=capture||!previews.current(capture)){if(bitmap!=null)bitmap.recycle();return;}
            previewCopying=false;
            if(bitmap!=null){previewCapture=null;previews.save(capture,bitmap);}
            else if(++previewAttempts>=3)previewCapture=null;
        });
    }
    private SegmentedControl segments(String[] titles,int selected,boolean enabled,java.util.function.IntConsumer changed){
        return new SegmentedControl(ui,titles,selected,enabled,changed);
    }
    private boolean saveNetworkSettings(boolean custom, EditText address, EditText number, EditText proxy) {
        String name = "remoto.torobyte.com";
        int value = 9099;
        if (custom) {
            name = address.getText().toString().trim();
            if (name.length() > 253 || !name.matches("[A-Za-z0-9.-]+") || name.startsWith(".") || name.endsWith(".")) {
                address.setError(L10n.tr("填写主机名或 IPv4 地址，不含协议和路径"));
                return false;
            }
            try { value = Integer.parseInt(number.getText().toString()); }
            catch (NumberFormatException e) { number.setError(L10n.tr("请输入 1–65535 范围内的端口")); return false; }
            if (value < 1 || value > 65535) { number.setError(L10n.tr("端口范围为 1–65535")); return false; }
        }
        String normalized = NativeSession.normalizeProxy(proxy.getText().toString());
        if (normalized == null) {
            proxy.setError(L10n.tr("代理地址无效。请输入网络管理员提供的 HTTP 代理，例如 proxy.example:8080。"));
            return false;
        }
        host = name;
        port = value;
        preferences.edit().putString("host", host).putInt("port", port)
                .putString(NativeSession.PROXY_PREFERENCE, normalized).apply();
        if (addressBookClient != null) addressBookClient.setServer(host, port);
        ensureSignaling();
        return true;
    }
    private void addressBook(){
        switchTab(1);
    }
    private void connectFromAddressBook(String deviceId,String savedPassword){
        if(session!=null)return;
        String cleanId=deviceId==null?"":deviceId.replaceAll("[^0-9]","");
        if(!cleanId.matches("[0-9]{9}")){
            toast(L10n.isEnglish()?"Invalid 9-digit device ID":"El ID del equipo debe tener 9 dígitos");
            return;
        }
        Runnable launch=()->{
            expectedHostKey=history.fingerprint(serverKey(),cleanId);
            if(savedPassword!=null&&!savedPassword.isEmpty()){
                rememberPassword=false;
                begin(cleanId,savedPassword,false);
            }else{
                connectOrPrompt(cleanId);
            }
        };
        if(!preferences.getBoolean("networkConsent",false)){
            consent(launch);
            return;
        }
        launch.run();
    }
    private void announcements(){
        installRoot("announcements",false);LinearLayout bar=navigation(L10n.tr("通知公告"),()->home(""));
        bar.removeViewAt(bar.getChildCount()-1);announcementRefresh=ui.iconButton("refresh",L10n.tr("刷新公告"),announcementInbox::refresh);bar.addView(announcementRefresh,ui.size(44,44));
        announcementView=new AnnouncementView(ui,announcementInbox,null,this::announcementDetail,this::connectAnnouncements);
        root.addView(announcementView,new LinearLayout.LayoutParams(-1,0,1));announcementInbox.refresh();renderAnnouncements();
    }
    private void announcementDetail(AnnouncementInbox.Item item){
        installRoot("announcement-detail",false);navigation(L10n.tr("公告详情"),this::announcements);
        announcementView=new AnnouncementView(ui,announcementInbox,item,this::announcementDetail,this::connectAnnouncements);
        root.addView(announcementView,new LinearLayout.LayoutParams(-1,0,1));announcementInbox.markRead(item);
    }
    private void connectAnnouncements(){
        if(!preferences.getBoolean("networkConsent",false))consent(()->{ensureSignaling();renderAnnouncements();});
        else{stopSignaling();ensureSignaling();}
    }
    private void renderAnnouncements(){
        if(announcementBadge!=null){int unread=announcementInbox.unread;announcementBadge.setText(unread>99?"99+":String.valueOf(unread));announcementBadge.setVisibility(unread>0?View.VISIBLE:View.GONE);
            if(android.os.Build.VERSION.SDK_INT>=30)((View)announcementBadge.getParent()).setStateDescription(unread>0?L10n.format("{0} 条未读",unread):L10n.tr("无未读公告"));}
        if(announcementRefresh!=null){boolean enabled=announcementInbox.isConnected()&&!announcementInbox.loading;announcementRefresh.setEnabled(enabled);announcementRefresh.setAlpha(enabled?1:.4f);}
        if(announcementView!=null)announcementView.render();
    }
    @Override public void announcement(JSONObject message){
        if(!preferences.getBoolean("networkConsent",false)||signalState!=1)return;
        if("announcements_changed".equals(message.optString("type")))announcementInbox.catalogChanged(message.optBoolean("reset_pages"));else announcementInbox.receive(message);
    }
    @Override public void announcementFailed(String requestId){announcementInbox.failed(requestId);}
    private void privacyPage(){
        LinearLayout content=formPage("privacy",L10n.tr("隐私与授权"),this::settings);LinearLayout card=section(content,"");boolean consent=preferences.getBoolean("networkConsent",false);link(card,L10n.tr("授权状态"),consent?L10n.tr("已授权"):L10n.tr("未授权"),()->{});ui.divider(card);link(card,L10n.tr("隐私政策"),"",this::privacyPolicyPage);
        footer(content,L10n.tr("设备身份及选择保存的访问密码使用 Android Keystore 加密。连接记录仅保存在本机，不纳入设备备份。剪贴板内容在结束会话时清除。离开应用后通过画中画或连接通知保持会话，可在应用或通知中断开。"));
        if(consent)content.addView(ui.action(L10n.tr("撤回联网授权"),RED,()->new AlertDialog.Builder(this).setTitle(L10n.tr("撤回联网授权？")).setMessage(L10n.tr("撤回后将停止远程连接、关闭画面预览保存并清除已有预览。连接记录和密码会保留，重新连接前需再次授权。")).setNegativeButton(L10n.tr("取消"),null).setPositiveButton(L10n.tr("撤回"),(d,w)->{preferences.edit().putBoolean("networkConsent",false).apply();appUpdates.setEnabled(false);previews.setEnabled(false);stopSignaling();announcementInbox.reset();privacyPage();}).show()));else content.addView(ui.primary(L10n.tr("阅读并授权"),()->consent(this::privacyPage)));
    }
    private void privacyPolicyPage(){
        installRoot("privacy-policy",false);navigation(L10n.tr("隐私政策"),this::privacyPage);
        root.addView(new PrivacyPolicyDocument(this).view(ui),new LinearLayout.LayoutParams(-1,0,1));
    }
    String applicationVersion(){
        try{return getPackageManager().getPackageInfo(getPackageName(),0).versionName;}catch(android.content.pm.PackageManager.NameNotFoundException error){return "";}
    }
    View updateDot(){View dot=new View(this);dot.setBackground(ui.background(RED,4));dot.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);return dot;}
    boolean hasNetworkConsent(){return preferences.getBoolean("networkConsent",false);}
    void checkAppUpdates(){
        if(hasNetworkConsent())appUpdates.checkNow();
        else consent(appUpdates::checkNow);
    }
    private boolean updatePromptShown = false;
    private boolean updateDownloading = false;

    private void renderAppUpdates(){
        boolean available=appUpdates.updateAvailable();
        if(settingsUpdateDot!=null)settingsUpdateDot.setVisibility(available?View.VISIBLE:View.GONE);
        if(aboutUpdateDot!=null)aboutUpdateDot.setVisibility(available?View.VISIBLE:View.GONE);
        if(aboutUpdateLabel!=null)aboutUpdateLabel.setVisibility(available?View.VISIBLE:View.GONE);
        if(settingsUpdateButton!=null)settingsUpdateButton.setContentDescription(available?L10n.tr("设置，有新版本"):L10n.tr("设置"));
        if(aboutUpdateRow!=null)aboutUpdateRow.setContentDescription(available?L10n.tr("关于，有新版本"):L10n.tr("关于"));
        if(aboutPages!=null&&page.equals("about"))aboutPages.renderUpdates();
        if(available&&!updatePromptShown&&!isFinishing()&&!page.equals("session")){
            updatePromptShown=true;
            showUpdateAvailableDialog();
        }
    }

    private void showUpdateAvailableDialog(){
        String ver=appUpdates.availableVersion;
        new AlertDialog.Builder(this)
            .setTitle(L10n.isEnglish()?"Update available (v"+ver+")":"Nueva actualización disponible (v"+ver+")")
            .setMessage(L10n.isEnglish()
                ?"A new version of Torobyte Remote is ready to download and install."
                :"Hay una nueva versión de Torobyte Remoto lista para descargar e instalar directamente.")
            .setNegativeButton(L10n.isEnglish()?"Later":"Más tarde",null)
            .setPositiveButton(L10n.isEnglish()?"Update now":"Actualizar ahora",(d,w)->installAvailableUpdate())
            .show();
    }

    void installAvailableUpdate(){
        String url=appUpdates.availableDownloadUrl;
        if(url==null||url.isEmpty()||!url.endsWith(".apk")){
            try{
                startActivity(new Intent(Intent.ACTION_VIEW,android.net.Uri.parse(
                    (url!=null&&url.startsWith("https://"))?url:"https://remoto.torobyte.com")));
            }catch(Exception e){
                toast(L10n.isEnglish()?"Unable to open browser":"No se pudo abrir el navegador");
            }
            return;
        }
        if(android.os.Build.VERSION.SDK_INT>=android.os.Build.VERSION_CODES.O&&!getPackageManager().canRequestPackageInstalls()){
            new AlertDialog.Builder(this)
                .setTitle(L10n.isEnglish()?"Allow app installation":"Permitir instalar actualizaciones")
                .setMessage(L10n.isEnglish()
                    ?"Enable 'Install unknown apps' for Torobyte Remote so Android can install the update directly."
                    :"Activa «Permitir desde esta fuente» para Torobyte Remoto y vuelve a presionar Actualizar ahora.")
                .setNegativeButton(L10n.isEnglish()?"Cancel":"Cancelar",null)
                .setPositiveButton(L10n.isEnglish()?"Open Settings":"Abrir Ajustes",(d,w)->{
                    try{
                        startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                            android.net.Uri.parse("package:"+getPackageName())));
                    }catch(Exception ignored){}
                })
                .show();
            return;
        }
        if(updateDownloading)return;
        updateDownloading=true;
        android.widget.LinearLayout box=ui.column();
        box.setPadding(ui.dp(20),ui.dp(18),ui.dp(20),ui.dp(14));
        TextView statusTv=ui.text(L10n.isEnglish()?"Downloading update…":"Descargando actualización…",14,false);
        box.addView(statusTv);
        ui.gap(box,10);
        android.widget.ProgressBar bar=new android.widget.ProgressBar(this,null,android.R.attr.progressBarStyleHorizontal);
        bar.setIndeterminate(true);
        bar.setMax(100);
        box.addView(bar,ui.size(-1,16));
        AlertDialog dlg=new AlertDialog.Builder(this)
            .setTitle("Torobyte Remoto v"+appUpdates.availableVersion)
            .setView(box)
            .setCancelable(false)
            .create();
        dlg.show();
        new Thread(()->{
            java.io.File outFile=ApkFileProvider.apkFile(this);
            javax.net.ssl.HttpsURLConnection conn=null;
            try{
                String currentUrl=url;
                for(int redir=0;redir<5;redir++){
                    conn=(javax.net.ssl.HttpsURLConnection)new java.net.URL(currentUrl).openConnection();
                    conn.setConnectTimeout(10000);
                    conn.setReadTimeout(30000);
                    conn.setInstanceFollowRedirects(false);
                    int code=conn.getResponseCode();
                    if(code==301||code==302||code==303||code==307||code==308){
                        String loc=conn.getHeaderField("Location");
                        conn.disconnect();
                        if(loc==null||loc.isEmpty())throw new java.io.IOException("Redirect sin destino");
                        currentUrl=loc;
                        continue;
                    }
                    if(code!=200)throw new java.io.IOException("HTTP "+code);
                    break;
                }
                long total=conn.getContentLengthLong();
                try(java.io.InputStream in=conn.getInputStream();
                    java.io.FileOutputStream fos=new java.io.FileOutputStream(outFile)){
                    byte[] buf=new byte[16384];
                    long done=0;
                    int n;
                    while((n=in.read(buf))!=-1){
                        fos.write(buf,0,n);
                        done+=n;
                        if(total>0){
                            final int pct=(int)Math.min(100,(done*100)/total);
                            final long mbDone=done/(1024*1024);
                            final long mbTot=Math.max(1,total/(1024*1024));
                            runOnUiThread(()->{
                                bar.setIndeterminate(false);
                                bar.setProgress(pct);
                                statusTv.setText("Descargando… "+pct+"% ("+mbDone+"/"+mbTot+" MB)");
                            });
                        }
                    }
                }
                runOnUiThread(()->{
                    updateDownloading=false;
                    dlg.dismiss();
                    try{
                        android.net.Uri apkUri=ApkFileProvider.apkUri(this);
                        Intent install=new Intent(Intent.ACTION_VIEW);
                        install.setDataAndType(apkUri,"application/vnd.android.package-archive");
                        install.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION|Intent.FLAG_ACTIVITY_NEW_TASK);
                        startActivity(install);
                    }catch(Exception err){
                        toast("Error al abrir instalador: "+err.getMessage());
                    }
                });
            }catch(Exception err){
                runOnUiThread(()->{
                    updateDownloading=false;
                    dlg.dismiss();
                    toast("Error al descargar actualización: "+err.getMessage());
                });
            }finally{
                if(conn!=null)conn.disconnect();
            }
        },"TorobyteApkUpdater").start();
    }
    private void about(){
        if(aboutPages==null)aboutPages=new AboutPages(this,ui,this::settings,appUpdates);aboutPages.show();
    }
    private void sendText(String value){sendTextEdit(0,value);}
    private boolean sendTextEdit(int count,String value){
        if(session==null)return false;
        if(session.textEdit(count,value))return true;
        toast(L10n.tr("当前远端不支持直接输入此文本，请使用支持文本输入的被控端版本，或通过剪贴板发送"));return false;
    }
    private void sendKeyChord(int code, int... modifiers) {
        if (!ready || session == null) return;
        // Capture ownership on the input thread before queuing the chord on RTC.
        int[] addedModifiers = Arrays.stream(RemoteShortcuts.normalize(modifiers))
                .filter(modifier -> !physicalKeyboard.isHeld(modifier)).toArray();
        session.chord(code, addedModifiers, !physicalKeyboard.isHeld(code));
    }
    private void shortcut(int code){sendKeyChord(code, hostPlatform.equals("macos") ? 0x5B : 0x11);}
    private void updateCursorDesktopSize() {
        if (video == null) return;
        JSONObject display = displays.optJSONObject(selectedDisplay);
        long width = display == null ? 0 : (long)display.optInt("right") - display.optInt("left");
        long height = display == null ? 0 : (long)display.optInt("bottom") - display.optInt("top");
        video.setCursorDesktopSize(width, height);
    }

    private void selectDisplay(){
        if(!ready)return;int count=Math.min(displays.length(),8);if(count==0){toast(L10n.tr("等待远端屏幕信息"));return;}String[] labels=new String[count];for(int i=0;i<count;i++){JSONObject display=displays.optJSONObject(i);labels[i]=(i+1)+" · "+(display==null?L10n.tr("显示器"):display.optString("name",L10n.tr("显示器")));}new AlertDialog.Builder(this).setTitle(L10n.tr("显示器")).setItems(labels,(d,w)->{if(session!=null){if(w!=selectedDisplay&&video!=null)video.resetViewport();selectedDisplay=w;updateCursorDesktopSize();session.control(4,w);if(controls!=null)controls.displayResolutions(displayResolutions,selectedDisplay);if(controls!=null)controls.resetVideoStatistics();}}).show();
    }
    private void secureAttention(){
        if(!ready||session==null)return;
        if(hostPlatform.equals("windows")&&remoteServiceAvailable){
            session.secureAttention();
            toast(L10n.isEnglish()?"Ctrl + Alt + Del sent":"Ctrl + Alt + Supr enviado");
            return;
        }
        sendKeyChord(46,new int[]{17,18});
        if(hostPlatform.equals("windows")&&!remoteServiceAvailable){
            controlFeedback(L10n.isEnglish()
                    ?"Sent Ctrl + Alt + Del (enable Torobyte Remoto service on host for lock screen)"
                    :"Ctrl + Alt + Supr enviado (activa el servicio Torobyte Remoto en Windows para pantalla de bloqueo)");
        }else{
            toast(L10n.isEnglish()?"Ctrl + Alt + Del sent":"Ctrl + Alt + Supr enviado");
        }
    }
    private void chooseFile(){
        if(!ready||session==null)return;
        openDocument(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"),PICK_FILE);
    }
    private void saveReceivedFile(){
        if(!ready||session==null||receivedFile==null)return;
        documentToSave=receivedFile;
        openDocument(new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("application/octet-stream").putExtra(Intent.EXTRA_TITLE,receivedFile.getName()),SAVE_FILE);
    }
    private void openDocument(Intent intent,int request){
        if(documentSession!=null)return;
        documentSession=session;releaseKeys();
        pictureInPicture.choosingDocument(true);updatePictureInPicture();
        try{startActivityForResult(intent,request);mainHandler.postDelayed(documentTimeout,5*60*1000);}
        catch(android.content.ActivityNotFoundException error){documentSession=null;documentToSave=null;pictureInPicture.choosingDocument(false);updatePictureInPicture();controlFeedback(L10n.tr("此设备没有可用的文件选择器"));}
    }
    @Override protected void onActivityResult(int request,int result,Intent data){
        super.onActivityResult(request,result,data);
        if(request!=PICK_FILE&&request!=SAVE_FILE)return;
        NativeSession source=documentSession;java.io.File saved=documentToSave;
        documentSession=null;documentToSave=null;mainHandler.removeCallbacks(documentTimeout);
        pictureInPicture.choosingDocument(false);updatePictureInPicture();
        if(source==null||source!=session||!ready||result!=RESULT_OK||data==null||data.getData()==null)return;
        if(request==PICK_FILE)source.sendFile(data.getData());else if(saved!=null)source.saveFile(saved,data.getData());
    }
    @Override public void fileTransfer(String name,double progress,boolean sending,java.io.File received){
        if(!ready)return;
        if(received!=null)receivedFile=received;
        String fileStatus=progress<0?L10n.format("{0} 传输失败",name):(sending?L10n.tr("发送 "):L10n.tr("接收 "))+name+(progress>=1?L10n.tr(" · 已完成"):" · "+(int)(progress*100)+"%");
        if(controls!=null)controls.fileStatus(fileStatus,receivedFile!=null);
        if(progress<0||progress>=1)toast(fileStatus);
    }
    @Override public void controlFeedback(String message){
        toast(message);
    }
    private void clipboard() {
        NativeSession target = session;
        if (!ready || target == null) return;
        EditText input = field(L10n.tr("要发送到远端的文本"),
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        input.setSingleLine(false);
        input.setMinLines(3);
        ClipboardManager clipboard = getSystemService(ClipboardManager.class);
        try {
            ClipData clip = clipboard.getPrimaryClip();
            if (clip != null) {
                for (int i = 0; i < clip.getItemCount(); i++) {
                    CharSequence text = clip.getItemAt(i).getText();
                    if (!TextUtils.isEmpty(text)) {
                        input.setText(text.toString());
                        break;
                    }
                }
            }
        } catch (SecurityException denied) {
            input.setError(L10n.tr("无法访问剪贴板，请重试。"));
        }
        AlertDialog dialog = new AlertDialog.Builder(this)
                .setTitle(L10n.tr("剪贴板")).setView(input)
                .setMessage(L10n.tr("发送后，在远程键盘中点击“粘贴”。接收的远端文本可手动复制到本机。"))
                .setNegativeButton(L10n.tr("关闭"), null)
                .setNeutralButton(L10n.tr("复制远端文本"), (d, w) -> {
                    if (!remoteClipboard.isEmpty()) {
                        clipboard.setPrimaryClip(ClipData.newPlainText("CrossDesk", remoteClipboard));
                    }
                })
                .setPositiveButton(L10n.tr("发送文本"), null).show();
        dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            String text = input.getText().toString();
            if (text.isEmpty()) {
                input.setError(L10n.tr("剪贴板中没有文本"));
                return;
            }
            byte[] bytes = text.getBytes(java.nio.charset.StandardCharsets.UTF_8);
            if (bytes.length > NativeSession.MAX_CLIPBOARD_BYTES) {
                input.setError(L10n.tr("文本超过 128 KB"));
                return;
            }
            if (text.indexOf('\0') >= 0 || !ready || session != target || target.isClosed()) {
                input.setError(L10n.tr("指令发送失败，请重试"));
                return;
            }
            target.sendClipboard(bytes);
            dialog.dismiss();
        });
    }
    void licenseDocument(String title,String value,Runnable back){
        installRoot("document:"+title,false);navigation(title,back);
        // Bound each selectable accessibility node while keeping every character of long notices.
        java.util.List<String> chunks=new java.util.ArrayList<>();
        for(int start=0;start<value.length();){int end=Math.min(start+4000,value.length());if(end<value.length()){int newline=value.lastIndexOf('\n',end-1);if(newline>start)end=newline+1;else if(Character.isHighSurrogate(value.charAt(end-1)))end--;}chunks.add(value.substring(start,end));start=end;}
        ListView paragraphs=new ListView(this);paragraphs.setBackgroundColor(Color.WHITE);paragraphs.setDivider(null);paragraphs.setClipToPadding(false);paragraphs.setPadding(0,dp(8),0,dp(8));
        paragraphs.setAdapter(new ArrayAdapter<String>(this,android.R.layout.simple_list_item_1,chunks){
            @Override public View getView(int position,View reuse,ViewGroup parent){
                TextView item=(TextView)super.getView(position,reuse,parent);item.setTextColor(INK);item.setTextSize(16);item.setAutoLinkMask(android.text.util.Linkify.WEB_URLS);item.setText(getItem(position));item.setTextIsSelectable(true);item.setLinksClickable(true);item.setLinkTextColor(BLUE);item.setPadding(dp(16),dp(8),dp(16),dp(8));return item;
            }
        });root.addView(paragraphs,new LinearLayout.LayoutParams(-1,0,1));
    }
    private void ensureSignaling(){
        if(!foreground||!preferences.getBoolean("networkConsent",false))return;
        if(signaling!=null&&!signaling.isClosed()&&signalingServer.equals(serverKey())
                && signaling.signalingProxy.equals(preferences.getString(NativeSession.PROXY_PREFERENCE, ""))) return;
        if(!announcementServer.equals(serverKey())){announcementInbox.reset();announcementServer=serverKey();}
        stopSignaling();signalState=0;signalError="";signalingServer=serverKey();
        signaling=new NativeSession(this,host,port,"","",this);
        renderSignaling();signaling.start();
    }
    private void stopSignaling(){
        mainHandler.removeCallbacks(presenceTick);recentPresence.setConnected(false,android.os.SystemClock.elapsedRealtime());
        announcementInbox.setConnected(false);
        if(signaling!=null)signaling.close();
        signaling=null;signalingServer="";localIdentity="";signalState=-1;signalError="";renderSignaling();
    }
    private void renderSignaling(){
        boolean consent=preferences.getBoolean("networkConsent",false);
        boolean connected=consent&&signalError.isEmpty()&&signalState==1;
        String label;int tint,background;
        if(!consent){label=L10n.tr("等待隐私授权");tint=0xFFB76A00;background=0xFFFFEBD2;}
        else if(!signalError.isEmpty()){label=signalError.contains("TLS")?L10n.tr("证书校验失败 · 点击重试"):L10n.tr("连接失败 · 点击重试");tint=RED;background=0xFFFFE8E6;}
        else if(connected){label=L10n.tr("已连接服务器");tint=GREEN;background=0xFFE5F4E8;}
        else{label=signalState==0?L10n.tr("正在连接服务器…"):signalState==4?L10n.tr("正在重连服务器…"):L10n.tr("未连接服务器 · 点击重试");tint=0xFFB76A00;background=0xFFFFEBD2;}
        if(signalBadge!=null){
            android.graphics.drawable.Drawable icon=connected?getDrawable(R.drawable.ic_check_circle):null;
            if(icon!=null){int size=dp(14);icon.setBounds(0,0,size,size);}
            signalBadge.setCompoundDrawablesRelative(icon,null,null,null);signalBadge.setCompoundDrawablePadding(dp(6));
            signalBadge.setText(label);signalBadge.setTextColor(tint);signalBadge.setBackground(ui.background(background,20));signalBadge.setContentDescription(signalError.isEmpty()?label:signalError+L10n.tr("，点击重试"));
        }
        if(identitySummary!=null)identitySummary.setText(!consent?L10n.tr("完成隐私授权后登记本机身份"):!localIdentity.isEmpty()?L10n.format("本机 ID  {0}",localIdentity):!signalError.isEmpty()?signalError:L10n.tr("正在获取本机 ID…"));
    }
    @Override public void signaling(int state,String deviceId){
        signalState=state;localIdentity=deviceId;signalError="";renderSignaling();
        if(state==1&&session!=null&&!ready)session.connectAs(deviceId);
        long now=android.os.SystemClock.elapsedRealtime();recentPresence.watch(history.list(serverKey()),now);
        recentPresence.setConnected(foreground&&preferences.getBoolean("networkConsent",false)&&state==1&&!deviceId.isEmpty(),now);
        mainHandler.removeCallbacks(presenceTick);if(recentPresence.isConnected())mainHandler.postDelayed(presenceTick,1000);
        // Platform announcements disabled in Torobyte Remoto mobile.
    }
    @Override public void presence(JSONObject message){recentPresence.receive(message,android.os.SystemClock.elapsedRealtime());}
    @Override public void status(String value){if(session!=null&&status!=null)status.setText(value);}
    @Override public void connected(){
        // Transport readiness can be reported again after ICE changes its selected path.
        // The first success consumes pendingPassword; a duplicate must not save it again.
        if(session==null||ready)return;ready=true;if(progressDialog!=null){progressDialog.dismiss();progressDialog=null;}
        try{history.save(serverKey(),connectedRemote,connectedRemote,hostPlatform,rememberPassword,pendingPassword,session.verifiedKey);}catch(Exception error){toast(L10n.tr("密码保存失败，本次连接仍可使用"));}pendingPassword="";sessionScreen();
        if(!canUsePictureInPicture())prepareBackgroundSession(true);
        if(videoSettings.supported&&videoSettings.requestId==0)updateVideoSettings(videoSettings.selection, 0);
        if(foreground&&preferences.getBoolean("networkConsent",false))remoteVersionCheck.connected();
    }
    @Override public void ended(String reason){
        if(session!=null)end(reason);
    }
    @Override public void signalingEnded(String reason){
        stopSignaling();signalError=reason;renderSignaling();
        if(session!=null&&!ready&&!connectedRemote.contains(":"))end(reason);
    }
    @Override public void hostKeyChanged(String oldKey,String newKey){
        String id=connectedRemote;
        end("");
        if(!foreground || !newKey.matches("[0-9a-f]{64}"))return;
        String keys=oldKey+"\n↓\n"+newKey;
        new AlertDialog.Builder(this).setMessage(L10n.tr("设备身份已变化。核对以下公钥指纹后，重新输入密码。")+"\n"+keys)
            .setNegativeButton(L10n.tr("取消"),null)
            .setNeutralButton(L10n.tr("复制指纹"),(d,w)->getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("CrossDesk",keys)))
            .setPositiveButton(L10n.tr("连接新设备"),(d,w)->{expectedHostKey=newKey;passwordSheet(id,"",true);}).show();
    }
    @Override public void passwordRejected(){
        if(session==null)return;
        String id=connectedRemote;boolean remember=rememberPassword;
        end("");
        // Let the user replace an expired credential; never retry it automatically.
        if(foreground)passwordSheet(id,L10n.tr("访问密码错误，请重新输入"),remember);
    }
    private void cancelVideoSettingsTimeout(){if(videoSettingsTimeout!=null)mainHandler.removeCallbacks(videoSettingsTimeout);videoSettingsTimeout=null;}
    private void showRemoteUpdate(){
        if(!ready||session==null||!foreground||pictureInPictureUi||isInPictureInPictureMode()||isFinishing()||!preferences.getBoolean("networkConsent",false))return;
        remoteUpdateDialog=new AlertDialog.Builder(this).setTitle(L10n.tr("升级提示")).setMessage(L10n.tr(RemoteVersionCheck.NOTICE)).setPositiveButton(L10n.tr("知道了"),null).create();
        remoteUpdateDialog.setOnDismissListener(dialog->remoteUpdateDialog=null);
        remoteUpdateDialog.setCanceledOnTouchOutside(false);
        remoteUpdateDialog.show();
    }
    private void resetRemoteVersionCheck(){
        remoteVersionCheck.reset();
        if(remoteUpdateDialog!=null){remoteUpdateDialog.dismiss();remoteUpdateDialog=null;}
    }
    private void cancelDisplayResolutionTimeout(){if(displayResolutionTimeout!=null)mainHandler.removeCallbacks(displayResolutionTimeout);displayResolutionTimeout=null;}
    private void updateDisplayResolution(RemoteDisplayResolutions.Mode mode){
        if(!ready||session==null||!hasNetworkConsent())return;
        RemoteDisplayResolutions.Display display=displayResolutions.display(selectedDisplay);
        if(!displayResolutions.pending&&display!=null&&display.supports(mode)&&display.current.same(mode)){
            session.rememberDisplayResolution(display);return;
        }
        RemoteDisplayResolutions.Request request=displayResolutions.begin(selectedDisplay,mode);if(request==null)return;
        cancelDisplayResolutionTimeout();session.displayResolution(request);
        if(controls!=null)controls.displayResolutions(displayResolutions,selectedDisplay);
        displayResolutionTimeout=()->{displayResolutions.expire(request.id);if(controls!=null)controls.displayResolutions(displayResolutions,selectedDisplay);};
        mainHandler.postDelayed(displayResolutionTimeout,10000);
    }
    @Override public void displayResolutionFailed(long requestId){
        displayResolutions.expire(requestId);
        if(!displayResolutions.pending)cancelDisplayResolutionTimeout();
        if(controls!=null)controls.displayResolutions(displayResolutions,selectedDisplay);
    }
    private RemoteVideoSettings loadVideoDefaults(SharedPreferences defaults) {
        android.util.DisplayMetrics metrics = getResources().getDisplayMetrics();
        return new RemoteVideoSettings(defaults, Math.max(metrics.widthPixels, metrics.heightPixels));
    }
    private void resetVideoSettings(){
        cancelDisplayResolutionTimeout();displayResolutions=new RemoteDisplayResolutions();
        cancelVideoSettingsTimeout();
        videoSettings = loadVideoDefaults(sessionDefaults);
    }
    private void updateVideoSettings(RemoteVideoSettings.Values value, int saveFields){
        if(!ready||session==null||!hasNetworkConsent())return;
        long request=videoSettings.begin(value, saveFields);if(request<0)return;
        cancelVideoSettingsTimeout();if(controls!=null)controls.videoSettings(videoSettings);session.videoSettings(value,request);
        videoSettingsTimeout=()->{videoSettings.expire(request);if(controls!=null)controls.videoSettings(videoSettings);};mainHandler.postDelayed(videoSettingsTimeout,5000);
    }
    @Override public void cursorChanged(int shape, RemoteCursorBitmap bitmap) { if (video != null) video.setCursor(shape, bitmap); }
    @Override public void data(JSONObject message){
        if(session==null)return;
        if(message.optInt("type",-1)==3||message.optInt("type",-1)==16){
            RemoteDisplayResolutions.Display confirmed=displayResolutions.receive(message);
            if(confirmed!=null&&session!=null)session.rememberDisplayResolution(confirmed);
            if(!displayResolutions.pending)cancelDisplayResolutionTimeout();
            if(controls!=null)controls.displayResolutions(displayResolutions,selectedDisplay);
            if(message.optInt("type",-1)==16)return;
        }
        if(message.optInt("type",-1)==5){JSONObject service=message.optJSONObject("service_status");remoteServiceAvailable=service!=null&&service.optBoolean("available",false);return;}
        if(message.optInt("type",-1)==12){if(!ready)return;videoSettings.receive(message);if(!videoSettings.pending)cancelVideoSettingsTimeout();if(controls!=null)controls.videoSettings(videoSettings);return;}
        JSONObject info=message.optJSONObject("host_info");
        if(info!=null){
            hostPlatform=info.optString("platform","");JSONArray list=info.optJSONArray("displays");if(list!=null){displays=list;updateCursorDesktopSize();}history.metadata(serverKey(),connectedRemote,info.optString("host_name"),hostPlatform);
            if(controls!=null)controls.setHostPlatform(hostPlatform);
            syncKeyboardCapture();
            if(video!=null)video.refreshCursorVisibility();
            if(controls!=null)controls.refreshTouchCapability();
            boolean wasSupported=videoSettings.supported;videoSettings.setSupported(info.optBoolean("supports_video_settings", false), info.optBoolean("supports_high_frame_rate", false));
            if(!videoSettings.supported)cancelVideoSettingsTimeout();
            if(controls!=null)controls.videoSettings(videoSettings);
            if(videoSettings.supported&&!wasSupported)updateVideoSettings(videoSettings.selection, 0);
            if(foreground&&preferences.getBoolean("networkConsent",false))remoteVersionCheck.hostInfo(info);
        }
    }
    private void dismissPrivacyUnlockDialog() {
        if (privacyUnlockDialog != null) { privacyUnlockDialog.dismiss(); privacyUnlockDialog = null; }
    }
    @Override public void privacyChanged() {
        if (controls != null && session != null) controls.privacyScreen(session.privacyScreen);
        if (!ready || session == null || !session.privacyScreen.unlockNotice) {
            dismissPrivacyUnlockDialog(); return;
        }
        if (!foreground || pictureInPictureUi || isInPictureInPictureMode() || isFinishing()) return;
        if (privacyUnlockDialog == null) {
            releaseKeys();
            if (controls != null) { controls.closeKeyboard(); controls.cancelMouseInput(); }
            if (video != null) video.releaseMouse();
            privacyUnlockDialog = new AlertDialog.Builder(this).setTitle(L10n.tr("隐私屏已被解锁"))
                .setMessage(L10n.tr("被控端已通过组合键解除隐私屏。点击“锁定”将重新开启隐私屏，并禁止本机使用组合键解锁。"))
                .setNegativeButton(L10n.tr("确认"), (dialog, which) -> {
                    if (session != null) session.privacyScreen.unlockNotice = false;
                    dismissPrivacyUnlockDialog();
                }).setPositiveButton(L10n.tr("锁定"), null).create();
            privacyUnlockDialog.setCancelable(false);
            privacyUnlockDialog.show();
            privacyUnlockDialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(view -> {
                if (session != null) session.lockPrivacy();
            });
        }
        String feedback = session.privacyScreen.feedback(android.os.SystemClock.elapsedRealtime());
        privacyUnlockDialog.setMessage(L10n.tr("被控端已通过组合键解除隐私屏。点击“锁定”将重新开启隐私屏，并禁止本机使用组合键解锁。")
            + (feedback.isEmpty() ? "" : "\n\n" + feedback));
        privacyUnlockDialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(
            !session.isViewOnly() && session.privacyScreen.canLock(android.os.SystemClock.elapsedRealtime()));
    }
    @Override public void videoSize(int width,int height){videoWidth=width;videoHeight=height;if(video!=null)video.videoSize(width,height);if(controls!=null)controls.videoSize(width,height);pictureInPicture.videoSize(width,height);updatePictureInPicture();}
    @Override public void clipboard(String value){remoteClipboard=value;}
    @Override public void statistics(RemoteNetworkStatistics.Snapshot value){if(controls!=null)controls.statistics(value);if(value.fps>0)capturePreviewIfNeeded();}
    @Override public boolean onGenericMotionEvent(MotionEvent event) {
        // Position-class touchpad wheels follow keyboard focus. Give local controls first refusal.
        if (resumed && "session".equals(page) && video != null && controls != null && controls.acceptsTouchpadScroll()
                && video.forwardRawTouchpadScroll(event)) return true;
        return super.onGenericMotionEvent(event);
    }

    private boolean acceptsRemoteKeys() {
        return foreground && resumed && ready && session != null && !session.isClosed() &&
                !session.isViewOnly() && "session".equals(page) && !pictureInPictureUi &&
                !isInPictureInPictureMode() && privacyUnlockDialog == null && hasWindowFocus();
    }

    private void syncKeyboardCapture() {
        if (Build.VERSION.SDK_INT < 36 || Build.VERSION.SDK_INT_FULL < Build.VERSION_CODES_FULL.BAKLAVA_1) return;
        View focus = getCurrentFocus();
        boolean capture = acceptsRemoteKeys() && "windows".equals(hostPlatform) &&
                controls != null && !controls.menuOpen() &&
                (!(focus instanceof EditText) || focus instanceof RemoteKeyboardInput);
        if (keyboardCaptureRequested == capture) return;
        keyboardCaptureRequested = capture;
        if (!capture) releaseKeys();
        Window window = getWindow();
        WindowManager.LayoutParams attrs = window.getAttributes();
        attrs.setKeyboardCaptureEnabled(capture);
        window.setAttributes(attrs);
    }

    private boolean useLayoutText() {
        return session != null && session.supportsTextInput() && controls != null && !controls.gameModeActive();
    }

    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        int keyCode = event.getKeyCode(), deviceId = event.getDeviceId();
        if (event.getAction() == KeyEvent.ACTION_UP) {
            // Release the original route even if the modifier state or focused view changed.
            if (keyCode == KeyEvent.KEYCODE_BACK && !RemotePhysicalKeyboard.isEscBack(event) &&
                    video != null && video.mouseInput.backButtonUp(deviceId)) return true;
            return physicalKeyboard.up(deviceId, keyCode) || super.dispatchKeyEvent(event);
        }
        if (event.getAction() != KeyEvent.ACTION_DOWN || !acceptsRemoteKeys() ||
                (controls != null && controls.menuOpen())) {
            return super.dispatchKeyEvent(event);
        }
        InputDevice device = event.getDevice();
        boolean hardware = device != null && !device.isVirtual() && (event.getFlags() & KeyEvent.FLAG_SOFT_KEYBOARD) == 0
                && event.isFromSource(InputDevice.SOURCE_KEYBOARD);
        View focus = getCurrentFocus();
        boolean remoteEditor = focus instanceof RemoteKeyboardInput;
        if (keyCode == KeyEvent.KEYCODE_BACK) {
            if (controls == null || controls.menuOpen() || (focus instanceof EditText && !remoteEditor))
                return super.dispatchKeyEvent(event);
            if (video != null && controls.acceptsRemappedMouseButton() && RemoteMouseInput.isRightButtonBack(event)) {
                video.mouseInput.backButtonDown(deviceId, event.getRepeatCount());
                return true;
            }
            if (!RemotePhysicalKeyboard.isEscBack(event)) return super.dispatchKeyEvent(event);
        }
        boolean shortcut = event.isCtrlPressed() || event.isAltPressed() || event.isMetaPressed() ||
                (hardware && physicalKeyboard.hasShortcutModifier());
        boolean layoutText = hardware && useLayoutText();
        if (layoutText && physicalKeyboard.layoutChord(event)) shortcut = false;
        final boolean forwardShortcut = shortcut;
        boolean forwarded = physicalKeyboard.down(event, hardware, layoutText, code -> {
            if (!(focus instanceof EditText)) return true;
            if (!remoteEditor) return false;
            return !((RemoteKeyboardInput) focus).isAcceptingInput() || forwardShortcut ||
                    code == 17 || code == 18 || code == 91 || code == 27 || code == 9 ||
                    (code >= 33 && code <= 40) || code == 45 || code == 46 || (code >= 112 && code <= 123);
        });
        if (!forwarded) return super.dispatchKeyEvent(event);
        if (remoteEditor && controls != null) controls.resetKeyboardContext();
        return true;
    }

    private void releaseKeys() { physicalKeyboard.releaseAll(); }
    private void navigateBack(){if(backAction==null)return;navigatingBack=true;try{backAction.run();}finally{navigatingBack=false;}}
    private void back() {
        if (session != null && ready) {
            if (controls != null) controls.dismissPanelOnBack();
            return;
        }
        pageHost.finish();
        if (session != null) end("");
        else if (backAction != null) navigateBack();
        else finish();
    }
    @Override public void onWindowFocusChanged(boolean focus) {
        super.onWindowFocusChanged(focus);
        syncKeyboardCapture();
        if (focus) {
            applySystemBars();
        } else {
            releaseKeys();
            if (video != null) video.releaseMouse();
        }
    }
    @Override public void onMultiWindowModeChanged(boolean multiWindow, Configuration config) {
        super.onMultiWindowModeChanged(multiWindow, config);
        applySystemBars();
    }
    // The manifest keeps key dispatch enabled so hardware Back events retain their source.
    @SuppressWarnings("deprecation")
    @android.annotation.SuppressLint("GestureBackNavigation") @Override public void onBackPressed(){back();}
    @Override public void onConfigurationChanged(Configuration config){
        super.onConfigurationChanged(config);
        releaseKeys();
        if(!page.equals("session"))updateHomeOrientation();
        else if(!isInPictureInPictureMode())applySessionOrientation();
        sizePasswordDialog();
        if(privacyDialog instanceof PrivacyConsentDialog)((PrivacyConsentDialog)privacyDialog).updateSize();
        if(controls!=null&&!pictureInPictureUi)controls.post(controls::constrainPanels);
        if(video!=null)video.post(this::updatePictureInPicture);
    }
    private boolean supportsPictureInPicture(){return getPackageManager().hasSystemFeature(android.content.pm.PackageManager.FEATURE_PICTURE_IN_PICTURE);}
    private boolean canUsePictureInPicture(){
        if(!preferences.getBoolean(AUTO_PICTURE_IN_PICTURE, true) || !supportsPictureInPicture())return false;
        android.app.AppOpsManager ops=getSystemService(android.app.AppOpsManager.class);
        int mode=ops.checkOpNoThrow(android.app.AppOpsManager.OPSTR_PICTURE_IN_PICTURE,android.os.Process.myUid(),getPackageName());
        return mode==android.app.AppOpsManager.MODE_ALLOWED||mode==android.app.AppOpsManager.MODE_DEFAULT;
    }
    private void captureBackgroundSession(){
        BackgroundSession retained=backgroundSession;if(retained==null)return;
        retained.identity=localIdentity;retained.signalState=signalState;retained.platform=hostPlatform;retained.displays=displays;
        retained.muted=muted;retained.selectedDisplay=selectedDisplay;retained.remoteServiceAvailable=remoteServiceAvailable;
        retained.clipboard=remoteClipboard;retained.videoSettings=videoSettings;retained.displayResolutions=displayResolutions;retained.receivedFile=receivedFile;
        retained.width=videoWidth;retained.height=videoHeight;
    }
    private boolean prepareBackgroundSession(boolean inform){
        if(!ready||session==null||session.isClosed()||isFinishing()||!hasNetworkConsent())return false;
        if(backgroundSession!=null&&!backgroundSession.ended)return RemoteSessionService.current()==backgroundSession;
        BackgroundSession retained=new BackgroundSession(this,session,host,port,connectedRemote);
        backgroundSession=retained;captureBackgroundSession();retained.attach(this);session.setListener(retained);
        if(!RemoteSessionService.retain(this,retained)){
            session.setListener(this);retained.detach(this);backgroundSession=null;
            if(inform)toast(L10n.tr("后台保活未能启动，请保持应用在前台"));return false;
        }
        if(inform){
            toast(L10n.tr("已启用后台保活，可从连接通知返回或断开"));
            requestBackgroundNotifications();
        }
        return true;
    }
    private void requestBackgroundNotifications(){
        if(android.os.Build.VERSION.SDK_INT>=33&&checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS)!=android.content.pm.PackageManager.PERMISSION_GRANTED&&!preferences.getBoolean("notificationPermissionAsked",false)){
            preferences.edit().putBoolean("notificationPermissionAsked",true).apply();
            requestPermissions(new String[]{android.Manifest.permission.POST_NOTIFICATIONS},43);
        }
    }
    private boolean restoreBackgroundSession(){
        BackgroundSession retained=backgroundSession!=null?backgroundSession:RemoteSessionService.current();
        if(retained==null)return false;
        if(retained.ended||retained.session.isClosed()||!hasNetworkConsent()||!host.equals(retained.host)||port!=retained.port){
            retained.detach(this);retained.finish(L10n.tr("后台连接已结束，请重新连接"));backgroundSession=null;
            if(session==retained.session)end(retained.endReason);return false;
        }
        boolean rebuild=session!=retained.session||video==null||!page.equals("session");
        backgroundSession=retained;session=retained.session;
        if(retained.signaling!=null){
            signaling=retained.signaling;retained.signaling=null;signaling.setListener(this);
            signalingServer=serverKey();localIdentity=retained.identity;signalState=retained.signalState;
        }
        connectedRemote=retained.remote;
        sessionDefaults = defaultsForDevice(connectedRemote);
        hostPlatform=retained.platform;displays=retained.displays;muted=retained.muted;selectedDisplay=retained.selectedDisplay;
        remoteServiceAvailable=retained.remoteServiceAvailable;remoteClipboard=retained.clipboard;receivedFile=retained.receivedFile;
        videoSettings=retained.videoSettings;displayResolutions=retained.displayResolutions;ready=true;retained.attach(this);
        if(rebuild)sessionScreen();else updateCursorDesktopSize();
        if(videoSettings.supported && videoSettings.requestId == 0) updateVideoSettings(videoSettings.selection, 0);
        if(retained.width>0&&retained.height>0)videoSize(retained.width,retained.height);
        if(controls!=null){controls.setHostPlatform(hostPlatform);controls.setMuted(muted);controls.videoSettings(videoSettings);controls.displayResolutions(displayResolutions,selectedDisplay);controls.fileStatus(retained.fileStatus,receivedFile!=null);}
        retained.setBackground(false);signaling(signalState,localIdentity);
        return true;
    }
    private android.app.PictureInPictureParams pictureInPictureParams(){
        Rect source = video==null||pictureInPictureUi||isInPictureInPictureMode()?null:video.pictureInPictureBounds();
        return pictureInPicture.parameters(source, canUsePictureInPicture());
    }
    private void updatePictureInPicture(){
        if(!supportsPictureInPicture()||isDestroyed())return;
        try{setPictureInPictureParams(pictureInPictureParams());}
        catch(IllegalArgumentException|IllegalStateException error){android.util.Log.w("CrossDesk","Picture in Picture parameters unavailable",error);}
    }
    private void enterRemotePictureInPicture(){
        if(isInPictureInPictureMode())return;
        if(!canUsePictureInPicture()){
            prepareBackgroundSession(false);return;
        }
        if(!pictureInPicture.canEnter()||session==null||session.isClosed()||isFinishing())return;
        android.app.PictureInPictureParams params=pictureInPictureParams();
        setPictureInPictureUi(true);
        boolean entered=false;
        try{entered=enterPictureInPictureMode(params);}
        catch(IllegalArgumentException|IllegalStateException error){android.util.Log.w("CrossDesk","Picture in Picture could not start",error);}
        if(!entered){setPictureInPictureUi(false);prepareBackgroundSession(false);}
    }
    private void setPictureInPictureUi(boolean value){
        pictureInPictureUi=value;
        syncKeyboardCapture();
        if(value){releaseKeys();hideKeyboard();pageHost.finish();if(disconnectDialog!=null)disconnectDialog.dismiss();if(remoteUpdateDialog!=null)remoteUpdateDialog.dismiss();}
        if(controls!=null)controls.setPictureInPicture(value);
        if(video!=null)video.setPictureInPicture(value);
        if(safeArea!=null)safeArea.requestApplyInsets();
    }
    @Override protected void onUserLeaveHint(){
        super.onUserLeaveHint();
        if(documentSession!=null)return;
        if(!canUsePictureInPicture()||!pictureInPicture.canEnter())prepareBackgroundSession(false);
        else if(android.os.Build.VERSION.SDK_INT<31)enterRemotePictureInPicture();
    }
    @Override public void onPictureInPictureModeChanged(boolean active,Configuration config){
        super.onPictureInPictureModeChanged(active,config);
        if(active){enteredPictureInPicture=true;markSignalingBackgrounded();}
        else if(resumed)verifySignaling();
        setPictureInPictureUi(active);
        if(!active&&video!=null)video.post(this::updatePictureInPicture);
    }
    @android.annotation.TargetApi(31)
    @Override public void onPictureInPictureUiStateChanged(android.app.PictureInPictureUiState state){
        super.onPictureInPictureUiStateChanged(state);
        if(android.os.Build.VERSION.SDK_INT>=35&&state.isTransitioningToPip())setPictureInPictureUi(true);
    }
    @Override protected void onResume(){super.onResume();resumed=true;verifySignaling();privacyChanged();if(!isInPictureInPictureMode())enteredPictureInPicture=false;setPictureInPictureUi(isInPictureInPictureMode());updatePictureInPicture();if(ready&&!canUsePictureInPicture())prepareBackgroundSession(true);if(backgroundSession!=null)requestBackgroundNotifications();}
    // onStart marks a new visit; focus/resume callbacks must not reopen a refused notice.
    @Override protected void onPause(){resumed=false;syncKeyboardCapture();releaseKeys();if(controls!=null)controls.cancelMouseInput();if(video!=null)video.releaseMouse();super.onPause();}
    @Override protected void onStart(){super.onStart();foreground=true;restoreBackgroundSession();appUpdates.setEnabled(preferences.getBoolean("networkConsent",false));if(!preferences.getBoolean("networkConsent",false))consent(this::renderSignaling);ensureSignaling();showConnectionMessage();}
    @Override protected void onStop(){dismissPrivacyUnlockDialog();if(controls!=null)controls.closeKeyboard();foreground=false;appUpdates.setEnabled(false);if(privacyDialog!=null)privacyDialog.dismiss();pageHost.finish();
        markSignalingBackgrounded();
        if(connectionDialog!=null)connectionDialog.dismiss();
        // Closing native PiP is an explicit end, not a request for invisible
        // fallback. An unavailable/failed PiP can hand its live session off.
        if(!isFinishing()&&!enteredPictureInPicture&&ready&&(backgroundSession!=null||documentSession==null)&&prepareBackgroundSession(false)){
            captureBackgroundSession();backgroundSession.detach(this);backgroundSession.setBackground(true);
            backgroundSession.signaling=signaling;
            if(signaling!=null){signaling.setListener(backgroundSession);signaling=null;}
            mainHandler.removeCallbacks(presenceTick);recentPresence.setConnected(false,android.os.SystemClock.elapsedRealtime());announcementInbox.setConnected(false);
            cancelDisplayResolutionTimeout();if(displayResolutions.pending)displayResolutions.expire(displayResolutions.requested.id);
            cancelVideoSettingsTimeout();if(videoSettings.pending)videoSettings.expire(videoSettings.requestId);
            resetRemoteVersionCheck();if(disconnectDialog!=null)disconnectDialog.dismiss();
        }else if(documentSession==null||documentSession!=session||isFinishing()){if(session!=null)end(isFinishing()?"":L10n.tr("远程窗口已关闭，或后台保活未能启动，会话已结束"));stopSignaling();}
        super.onStop();}
    @Override protected void onDestroy(){
        releaseKeys();
        getSystemService(InputManager.class).unregisterInputDeviceListener(inputDevices);
        getSystemService(android.net.ConnectivityManager.class).unregisterNetworkCallback(signalingNetwork);dismissPrivacyUnlockDialog();mainHandler.removeCallbacks(documentTimeout);documentSession=null;documentToSave=null;appUpdates.setEnabled(false);pageHost.finish();resetRemoteVersionCheck();cancelVideoSettingsTimeout();cancelDisplayResolutionTimeout();previews.removeListener(previewChanged);if(privacyDialog!=null)privacyDialog.dismiss();if(previewDialog!=null)previewDialog.dismiss();announcementInbox.close();if(disconnectDialog!=null)disconnectDialog.dismiss();if(passwordDialog!=null)passwordDialog.dismiss();if(progressDialog!=null)progressDialog.dismiss();
        if(connectionDialog!=null)connectionDialog.dismiss();
        boolean retained=!isFinishing()&&backgroundSession!=null&&!backgroundSession.ended&&RemoteSessionService.current()==backgroundSession;
        if(backgroundSession!=null){
            backgroundSession.detach(this);
            if(!retained)backgroundSession.finish("");
        }
        if(!retained){if(session!=null)session.close();stopSignaling();}else{mainHandler.removeCallbacks(presenceTick);session=signaling=null;}
        super.onDestroy();}
}
