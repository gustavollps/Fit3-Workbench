package dev.fit3.home;

import android.app.*;
import android.content.*;
import android.net.Uri;

/**
 * Exact alarms for list-item reminders. An alarm carries only the item id and time; the text is read when it fires,
 * and only while the phone is unlocked. Fired while locked, the notice says only that a reminder is due. Alarms are
 * rebuilt from the database after a reboot or an app update, and a reminder missed while the phone was off fires then.
 */
public final class ListReminders extends BroadcastReceiver {
    private static final java.util.concurrent.ExecutorService IO=java.util.concurrent.Executors.newSingleThreadExecutor();
    static final String FIRE="dev.fit3.home.LIST_REMINDER",DONE="dev.fit3.home.LIST_ITEM_DONE",EXTRA_ITEM="item_id",EXTRA_AT="remind_at";
    private static final String CHANNEL="list_reminders";

    static ListsTools.Alarms alarms(Context context){
        Context app=context.getApplicationContext();
        return new ListsTools.Alarms(){
            public void sync(NotesStore.Item item){ListReminders.sync(app,item);}
            public void cancel(String itemId){ListReminders.cancel(app,itemId);}
        };
    }
    private static PendingIntent fire(Context context,String itemId,long at,int flags){
        Intent intent=new Intent(FIRE).setClass(context,ListReminders.class).setData(Uri.fromParts("item",itemId,null)).putExtra(EXTRA_ITEM,itemId).putExtra(EXTRA_AT,at);
        return PendingIntent.getBroadcast(context,0,intent,flags|PendingIntent.FLAG_IMMUTABLE);
    }
    static int notificationId(String itemId){return 0x4C000000|(itemId.hashCode()&0xFFFFFF);}
    /** @param at the saved reminder time, which the alarm carries so a moved reminder is recognized; @param trigger when it rings */
    static void schedule(Context context,String itemId,long at,long trigger){
        AlarmManager alarms=context.getSystemService(AlarmManager.class);PendingIntent pending=fire(context,itemId,at,PendingIntent.FLAG_UPDATE_CURRENT);
        if(android.os.Build.VERSION.SDK_INT < 31 || alarms.canScheduleExactAlarms())alarms.setExactAndAllowWhileIdle(AlarmManager.RTC_WAKEUP,trigger,pending);else alarms.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP,trigger,pending);
    }
    static void cancel(Context context,String itemId){
        PendingIntent pending=fire(context,itemId,0,PendingIntent.FLAG_NO_CREATE);
        if(pending!=null){context.getSystemService(AlarmManager.class).cancel(pending);pending.cancel();}
        context.getSystemService(NotificationManager.class).cancel(notificationId(itemId));
    }
    /** Schedules the item's reminder, or cancels it when the item is done or has none. */
    public static void sync(Context context,NotesStore.Item item){
        if(item==null)return;
        if(item.done()||item.remindAt()<=0)cancel(context,item.id());else schedule(context,item.id(),item.remindAt(),item.remindAt());
    }
    /** Rebuilds every alarm in the background, after a force stop cleared them; harmless when they are already set. */
    static void restoreLater(Context context){
        IO.execute(()->{try{restore(context,NotesStore.get(context));}catch(RuntimeException ignored){}});
    }
    /** Rebuilds every alarm from the database; reminders already due fire in a few seconds. */
    static void restore(Context context,NotesStore store){
        long soon=System.currentTimeMillis()+5_000;
        for(NotesStore.Reminder reminder:store.reminders())schedule(context,reminder.itemId(),reminder.at(),Math.max(reminder.at(),soon));
    }

    @Override public void onReceive(Context context,Intent intent){
        NotesStore store=NotesStore.get(context);String action=intent.getAction();
        if(Intent.ACTION_BOOT_COMPLETED.equals(action)||Intent.ACTION_MY_PACKAGE_REPLACED.equals(action)){
            PendingResult pending=goAsync();IO.execute(()->{try{restore(context,store);}catch(RuntimeException ignored){}finally{pending.finish();}});return;
        }
        String itemId=intent.getStringExtra(EXTRA_ITEM);if(itemId==null)return;
        if(FIRE.equals(action)){
            long at=intent.getLongExtra(EXTRA_AT,0);PendingResult pending=goAsync();
            IO.execute(()->{try{notifyDue(context,store,itemId,at);}catch(RuntimeException ignored){}finally{pending.finish();}});
        }else if(DONE.equals(action)){
            // The action asks the system to unlock first; a still-locked phone leaves the item and its notice alone.
            
            if(context.getSystemService(KeyguardManager.class).isDeviceLocked())return;
            PendingResult pending=goAsync();
            IO.execute(()->{try{NotesStore.Item item=store.item(itemId);if(item!=null&&!item.done())sync(context,store.saveItem(itemId,item.text(),true,item.due(),item.remindAt()));
                context.getSystemService(NotificationManager.class).cancel(notificationId(itemId));}catch(RuntimeException ignored){}finally{pending.finish();}});
        }
    }
    private static void notifyDue(Context context,NotesStore store,String itemId,long at){
        if(!store.reminded(itemId,at))return;
        NotificationManager notifications=context.getSystemService(NotificationManager.class);
        notifications.createNotificationChannel(new NotificationChannel(CHANNEL,context.getString(R.string.lists_reminder_channel),NotificationManager.IMPORTANCE_HIGH));
        Intent open=new Intent(context,MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK|Intent.FLAG_ACTIVITY_CLEAR_TOP).putExtra("tab","todo").putExtra(TodoLists.EXTRA_ITEM,itemId);
        PendingIntent show=PendingIntent.getActivity(context,notificationId(itemId),open,PendingIntent.FLAG_UPDATE_CURRENT|PendingIntent.FLAG_IMMUTABLE);
        Notification hidden=new Notification.Builder(context,CHANNEL).setSmallIcon(R.drawable.ic_notification_band).setContentTitle(context.getString(R.string.lists_reminder_title))
            .setContentText(context.getString(R.string.lists_reminder_locked)).build();
        Notification.Builder notice=new Notification.Builder(context,CHANNEL).setSmallIcon(R.drawable.ic_notification_band).setCategory(Notification.CATEGORY_REMINDER)
            .setAutoCancel(true).setContentIntent(show).setVisibility(Notification.VISIBILITY_PRIVATE).setPublicVersion(hidden);
        if(context.getSystemService(KeyguardManager.class).isDeviceLocked()){
            // Item text stays behind the unlock gate; opening the notice asks to unlock and shows the item.
            notifications.notify(notificationId(itemId),notice.setContentTitle(context.getString(R.string.lists_reminder_title)).setContentText(context.getString(R.string.lists_reminder_locked)).build());
            return;
        }
        NotesStore.Item item=store.item(itemId);if(item==null||item.done())return;
        NotesStore.ListInfo list=store.list(item.listId());
        Intent done=new Intent(DONE).setClass(context,ListReminders.class).setData(Uri.fromParts("item",itemId,null)).putExtra(EXTRA_ITEM,itemId);
        Notification.Action.Builder checkBuilder=new Notification.Action.Builder(null,context.getString(R.string.lists_mark_done),PendingIntent.getBroadcast(context,1,done,PendingIntent.FLAG_UPDATE_CURRENT|PendingIntent.FLAG_IMMUTABLE));
        if(android.os.Build.VERSION.SDK_INT>=31)checkBuilder.setAuthenticationRequired(true);
        Notification.Action check=checkBuilder.build();
        String detail=list==null?"":list.name();if(!item.due().isEmpty())detail+=(detail.isEmpty()?"":" · ")+TodoLists.dueLabel(context,item.due());
        notifications.notify(notificationId(itemId),notice.setContentTitle(item.text()).setContentText(detail).addAction(check).build());
    }
}
