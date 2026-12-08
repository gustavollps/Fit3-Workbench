package dev.fit3.home;

import android.animation.ObjectAnimator;
import android.animation.ValueAnimator;
import android.app.Activity;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.view.View;
import android.view.animation.LinearInterpolator;
import android.widget.ImageButton;
import android.widget.Toast;
import kotlin.Unit;
import kotlin.jvm.functions.Function1;

/** Sync icon, with progress and failure feedback, shared by the embedded checklist screens. */
final class ListSyncUi {
    private final Activity activity;
    private final Function1<SyncStatus,Unit> listener;
    private ImageButton button;
    private ObjectAnimator spin;
    private boolean manual;
    ListSyncUi(Activity a,Runnable refresh){
        activity=a;
        listener=s->{a.runOnUiThread(()->{
            style();
            if(s.getState()==SyncPhase.DONE && s.getMarked()>0)refresh.run();
            if(manual && s.getState()!=SyncPhase.SYNCING){
                Toast.makeText(a,s.getState()==SyncPhase.DONE?"To-do sync complete":s.getMessage(),Toast.LENGTH_LONG).show();
                manual=false;
            }
        });return Unit.INSTANCE;};
    }
    void start(){if(!SyncRunner.INSTANCE.getListeners().contains(listener))SyncRunner.INSTANCE.getListeners().add(listener);style();}
    void stop(){SyncRunner.INSTANCE.getListeners().remove(listener);stopSpin();}
    void auto(){if(android.os.Build.VERSION.SDK_INT>=31 && activity.checkSelfPermission(android.Manifest.permission.BLUETOOTH_CONNECT)!=PackageManager.PERMISSION_GRANTED)return;SyncRunner.INSTANCE.request(activity,null);}
    void permissionResult(boolean granted){if(granted)request();else Toast.makeText(activity,R.string.todo_allow_nearby,Toast.LENGTH_LONG).show();}
    private void request(){
        if(SyncRunner.INSTANCE.isRunning()){Toast.makeText(activity,R.string.todo_syncing_button,Toast.LENGTH_SHORT).show();return;}
        if(android.os.Build.VERSION.SDK_INT>=31 && activity.checkSelfPermission(android.Manifest.permission.BLUETOOTH_CONNECT)!=PackageManager.PERMISSION_GRANTED){activity.requestPermissions(new String[]{android.Manifest.permission.BLUETOOTH_CONNECT},31);return;}
        manual=true;SyncRunner.INSTANCE.request(activity,null);style();
    }
    View newButton(){
        stopSpin();button=new ImageButton(activity);button.setImageResource(R.drawable.ic_nav_sync);button.setBackgroundColor(android.graphics.Color.TRANSPARENT);
        button.setMinimumWidth(ListUi.dp(activity,44));button.setMinimumHeight(ListUi.dp(activity,44));button.setPadding(ListUi.dp(activity,10),ListUi.dp(activity,10),ListUi.dp(activity,10),ListUi.dp(activity,10));button.setOnClickListener(v->{
            SyncStatus last=SyncRunner.INSTANCE.getStatus();
            if(!SyncRunner.INSTANCE.isRunning() && last!=null && last.getState()==SyncPhase.ERROR){
                String detail=last.getMessage().isEmpty()?activity.getString(R.string.todo_state_error):last.getMessage();
                new android.app.AlertDialog.Builder(activity).setTitle(R.string.todo_state_error).setMessage(detail)
                    .setPositiveButton(R.string.todo_sync_now,(d,w)->request()).setNegativeButton(android.R.string.cancel,null).show();
            }else request();
        });style();return button;
    }
    private void style(){
        if(button==null)return;
        SyncStatus status=SyncRunner.INSTANCE.getStatus();boolean running=SyncRunner.INSTANCE.isRunning();
        int color=running?ListUi.accent(activity):status!=null && status.getState()==SyncPhase.ERROR?activity.getColor(R.color.danger):activity.getColor(R.color.text);
        button.setImageTintList(ColorStateList.valueOf(color));button.setContentDescription(activity.getString(running?R.string.todo_syncing_button:R.string.todo_sync_now));
        if(running && spin==null){spin=ObjectAnimator.ofFloat(button,"rotation",0f,-360f);spin.setDuration(1000);spin.setRepeatCount(ValueAnimator.INFINITE);spin.setInterpolator(new LinearInterpolator());spin.start();}
        else if(!running)stopSpin();
    }
    private void stopSpin(){if(spin!=null){spin.cancel();spin=null;}if(button!=null)button.setRotation(0);}
}
