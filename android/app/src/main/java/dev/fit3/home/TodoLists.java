package dev.fit3.home;

import android.app.*;
import android.content.Context;
import android.content.Intent;
import android.graphics.Paint;
import android.os.Bundle;
import android.text.format.DateUtils;
import android.view.*;
import android.view.inputmethod.EditorInfo;
import android.widget.*;
import java.time.*;
import java.util.*;

/**
 * To-do, shopping and other checklists embedded in the main To-do tab.
 * Every read and write runs off the UI thread because it decrypts; only the newest load may render.
 */
final class TodoLists {
    static final String EXTRA_ITEM="item_id",EXTRA_LIST="list_id";
    private NotesStore notes; private final java.util.concurrent.ExecutorService io=java.util.concurrent.Executors.newSingleThreadExecutor();private LinearLayout root;private String current;private int generation;private boolean keepAdding;
    private ListsTools.Alarms alarms;
    // Band sync runs on leaving a list (or backgrounding the app) only if this visit changed it.
    private ListSyncUi sync;private String visit;private boolean dirty,syncAfter;private int inflight;

    private final Activity activity;
    private final FrameLayout container;
    private boolean visible;
    private String pendingItem;

    TodoLists(Activity activity, Bundle state) {
        this.activity=activity;container=new FrameLayout(activity);notes=NotesStore.get(activity);alarms=ListReminders.alarms(activity);
        sync=new ListSyncUi(activity,this::refresh);ListReminders.restoreLater(activity);
        current=state==null?null:state.getString(EXTRA_LIST);
    }
    View view(){return container;}
    void show(){visible=true;sync.start();if(pendingItem!=null){String item=pendingItem;pendingItem=null;openItem(item);}else refresh();}
    void hide(){visible=false;++generation;flush();sync.stop();}
    void destroy(){hide();io.shutdown();}
    void save(Bundle out){if(current!=null)out.putString(EXTRA_LIST,current);}
    boolean back(){if(current==null)return false;overview();return true;}
    void home(){if(current!=null)overview();}
    void permissionResult(boolean granted){sync.permissionResult(granted);}
    void openItem(String item){
        if(!visible){pendingItem=item;return;}
        if(item!=null)load(()->{NotesStore.Item found=notes.item(item);return found==null?null:found.listId();},id->{if(id!=null)open(id);else overview();});
    }

    /** Opening a list is local; a different list ends the previous visit. */
    private void enter(String listId){if(!visible || listId.equals(visit))return;leave();visit=listId;dirty=false;}
    private void leave(){flush();visit=null;}
    /** Syncs now if this visit changed something, once the pending writes have finished (the band reads the lists through the provider). */
    private void flush(){if(!dirty)return;dirty=false;if(inflight>0)syncAfter=true;else if(sync!=null)sync.auto();}

    interface Work<T>{T run()throws Exception;}
    /** Runs a store call off the UI thread, then shows its result if this is still the newest load. */
    private <T> void load(Work<T> work,java.util.function.Consumer<T> done){
        int mine=++generation;
        io.execute(()->{T value=null;String error=null;try{value=work.run();}catch(Exception e){error=(e.getMessage()==null ? e.toString() : e.getMessage());}
            T result=value;String failure=error;
            activity.runOnUiThread(()->{if(activity.isDestroyed()||!visible||mine!=generation)return;if(failure!=null){Toast.makeText(activity,failure,Toast.LENGTH_LONG).show();return;}done.accept(result);});});
    }
    /** A change, then a reload of the screen being shown. */
    private void change(Work<Object> work){
        if(visit!=null)dirty=true;inflight++;
        io.execute(()->{String error=null;try{work.run();}catch(Exception e){error=(e.getMessage()==null ? e.toString() : e.getMessage());}String failure=error;
            activity.runOnUiThread(()->{inflight--;if(inflight==0&&syncAfter){syncAfter=false;if(sync!=null)sync.auto();}if(activity.isDestroyed())return;if(failure!=null)Toast.makeText(activity,failure,Toast.LENGTH_LONG).show();refresh();});});
    }
    private void refresh(){if(!visible)return;if(current!=null)open(current);else overview();}
    private String shown;
    /** Replaces the screen; redrawing the same list or the overview keeps its scroll position. */
    private void frame(View bar,View content){
        String screen=current==null?"":current;int keep=-1;
        if(screen.equals(shown)&&root!=null&&root.getChildCount()>1&&root.getChildAt(1) instanceof ScrollView old)keep=old.getScrollY();shown=screen;
        if(keep>0&&content instanceof ScrollView next){int y=keep;next.post(()->next.scrollTo(0,y));}
        root=ListUi.column(activity);root.setBackgroundColor(ListUi.color(activity,R.color.background));root.addView(bar);root.addView(content,new LinearLayout.LayoutParams(-1,0,1));container.removeAllViews();container.addView(root);
    }
    private ScrollView scroll(LinearLayout body){
        ScrollView view=new ScrollView(activity);view.setFillViewport(true);int side=ListUi.sidePadding(activity);body.setPadding(side,ListUi.dp(activity,8),side,ListUi.dp(activity,24));view.addView(body);return view;
    }

    // ---- all lists ----
    private void overview(){
        current=null;leave();
        load(()->{notes.ensureFixedLists();return notes.lists();},lists->{
            LinearLayout content=ListUi.column(activity);
            if(lists.isEmpty())content.addView(ListUi.secondary(activity,activity.getString(R.string.lists_empty)));
            else{
                LinearLayout card=ListUi.section(content,activity.getString(R.string.lists_title));
                for(NotesStore.ListInfo list:lists){
                    LinearLayout row=ListUi.settingsRow(activity,list.name(),counts(list),null,true,false,()->open(list.id()));
                    if(!NotesStore.fixedName(list.name()))row.setOnLongClickListener(v->{listMenu(list);return true;});ListUi.addRow(card,row);
                }
            }
            frame(ListUi.topBar(activity,activity.getString(R.string.todo_title),ListUi.iconButton(activity,R.drawable.ic_nav_sync,R.string.lists_new,ListUi.Look.GHOST,()->nameDialog(R.string.lists_new,"",name->load(()->notes.createList(name),this::open))),sync.newButton()),scroll(content));
        });
    }
    private String counts(NotesStore.ListInfo list){
        String open=activity.getResources().getQuantityString(R.plurals.lists_open,list.open(),list.open());
        return list.done()==0?open:open+" · "+activity.getResources().getQuantityString(R.plurals.lists_done,list.done(),list.done());
    }
    private void listMenu(NotesStore.ListInfo list){
        new AlertDialog.Builder(activity).setTitle(list.name()).setItems(new String[]{activity.getString(R.string.lists_rename),activity.getString(R.string.lists_delete)},(d,w)->{
            if(w==0)nameDialog(R.string.lists_rename,list.name(),name->change(()->{notes.renameList(list.id(),name);return null;}));
            else confirmDeleteList(list);
        }).show();
    }
    private void confirmDeleteList(NotesStore.ListInfo list){
        new AlertDialog.Builder(activity).setMessage(activity.getString(R.string.lists_delete_confirm,list.name())).setPositiveButton(R.string.notes_delete,(d,w)->{
            current=null;change(()->{for(NotesStore.Item item:notes.items(list.id()))alarms.cancel(item.id());notes.delete(list.id());return null;});
        }).setNegativeButton(android.R.string.cancel,null).show();
    }
    private void nameDialog(int title,String value,java.util.function.Consumer<String> done){
        EditText field=ListUi.field(activity,activity.getString(R.string.lists_name_hint),value);field.setSingleLine(true);
        FrameLayout box=new FrameLayout(activity);int side=ListUi.sidePadding(activity);box.setPadding(side,ListUi.dp(activity,8),side,0);box.addView(field);
        AlertDialog dialog=new AlertDialog.Builder(activity).setTitle(title).setView(box).setPositiveButton(android.R.string.ok,(d,w)->{String name=field.getText().toString().trim();if(!name.isEmpty())done.accept(name);})
            .setNegativeButton(android.R.string.cancel,null).create();
        dialog.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE);dialog.show();field.requestFocus();
    }

    // ---- one list ----
    private void open(String listId){
        current=listId;
        record Loaded(NotesStore.ListInfo info,List<NotesStore.Item> items){}
        load(()->{NotesStore.ListInfo info=notes.list(listId);return new Loaded(info,info==null?Collections.emptyList():notes.items(listId));},loaded->{
            if(loaded.info()==null){overview();return;}
            enter(listId);
            NotesStore.ListInfo info=loaded.info();LinearLayout content=ListUi.column(activity);
            LinearLayout add=ListUi.row(activity);add.setGravity(Gravity.CENTER_VERTICAL);
            EditText field=ListUi.field(activity,activity.getString(R.string.lists_add_hint),"");field.setSingleLine(true);field.setImeOptions(EditorInfo.IME_ACTION_DONE);
            Runnable submit=()->{String text=field.getText().toString().trim();if(text.isEmpty())return;field.setText("");keepAdding=true;change(()->notes.addItem(listId,text,"",0));};
            field.setOnEditorActionListener((v,action,event)->{submit.run();return true;});
            add.addView(field,ListUi.fill());
            View plus=ListUi.button(activity,activity.getString(R.string.lists_add),ListUi.Kind.PRIMARY,submit);LinearLayout.LayoutParams gap=new LinearLayout.LayoutParams(-2,-2);gap.setMarginStart(ListUi.dp(activity,8));add.addView(plus,gap);
            content.addView(add,ListUi.wide());ListUi.gap(content,16);
            List<NotesStore.Item> open=new ArrayList<>(),done=new ArrayList<>();for(NotesStore.Item item:loaded.items())(item.done()?done:open).add(item);
            if(open.isEmpty())content.addView(ListUi.secondary(activity,activity.getString(done.isEmpty()?R.string.lists_items_empty:R.string.lists_all_done)));
            else{LinearLayout card=ListUi.section(content,activity.getString(R.string.lists_to_do));for(NotesStore.Item item:open)ListUi.addRow(card,itemRow(item));}
            if(!done.isEmpty()){
                if(open.isEmpty())ListUi.gap(content,16);
                LinearLayout card=ListUi.section(content,activity.getString(R.string.lists_completed,done.size()));for(NotesStore.Item item:done)ListUi.addRow(card,itemRow(item));
                content.addView(ListUi.button(activity,activity.getString(R.string.lists_clear_done),ListUi.Kind.TEXT,()->new AlertDialog.Builder(activity).setMessage(activity.getResources().getQuantityString(R.plurals.lists_clear_confirm,done.size(),done.size()))
                    .setPositiveButton(R.string.notes_delete,(d,w)->change(()->{List<String> ids=new ArrayList<>();for(NotesStore.Item item:done)ids.add(item.id());notes.removeItems(ids);for(String id:ids)alarms.cancel(id);return null;}))
                    .setNegativeButton(android.R.string.cancel,null).show()),ListUi.wide());
            }
            View back=ListUi.iconButton(activity,R.drawable.ic_nav_band,R.string.nav_back,ListUi.Look.GHOST,this::overview);
            View bar=NotesStore.fixedName(info.name())?ListUi.topBar(activity,info.name(),back,sync.newButton()):
                ListUi.topBar(activity,info.name(),back,ListUi.iconButton(activity,R.drawable.ic_nav_sync,R.string.lists_rename,ListUi.Look.GHOST,()->nameDialog(R.string.lists_rename,info.name(),name->change(()->{notes.renameList(listId,name);return null;}))),
                ListUi.iconButton(activity,R.drawable.ic_nav_sync,R.string.lists_delete,ListUi.Look.GHOST,()->confirmDeleteList(info)),sync.newButton());
            frame(bar,scroll(content));
            if(keepAdding){keepAdding=false;field.requestFocus();}
        });
    }
    private View itemRow(NotesStore.Item item){
        LinearLayout row=ListUi.settingsRow(activity,item.text(),detail(item),null,false,false,()->editItem(item));
        TextView title=(TextView)((LinearLayout)row.getChildAt(0)).getChildAt(0);
        if(item.done()){title.setPaintFlags(title.getPaintFlags()|Paint.STRIKE_THRU_TEXT_FLAG);title.setTextColor(ListUi.color(activity,R.color.text_secondary));}
        CheckBox box=new CheckBox(activity);box.setChecked(item.done());box.setContentDescription(activity.getString(R.string.lists_mark_done));box.setButtonTintList(android.content.res.ColorStateList.valueOf(ListUi.accent(activity)));
        // Re-read first: a reminder or the assistant may have changed the item since this row was drawn.
        box.setOnCheckedChangeListener((v,on)->change(()->{NotesStore.Item fresh=notes.item(item.id());return fresh==null?null:alarmed(notes.saveItem(fresh.id(),fresh.text(),on,fresh.due(),fresh.remindAt()));}));
        LinearLayout.LayoutParams params=new LinearLayout.LayoutParams(-2,-2);params.setMarginEnd(ListUi.dp(activity,8));row.addView(box,0,params);
        return row;
    }
    private Object alarmed(NotesStore.Item item){alarms.sync(item);return item;}
    private String detail(NotesStore.Item item){
        List<String> parts=new ArrayList<>();
        if(!item.due().isEmpty()){String label=activity.getString(R.string.lists_due,dueLabel(activity,item.due()));if(!item.done()&&ListsTools.overdue(item.due(),Instant.now(),ZoneId.systemDefault()))label=activity.getString(R.string.lists_overdue,label);parts.add(label);}
        if(!item.done()&&item.remindAt()>0)parts.add(activity.getString(R.string.lists_reminder_at,when(activity,item.remindAt(),true)));
        return String.join(" · ",parts);
    }
    static String when(Context context,long millis,boolean time){
        return DateUtils.formatDateTime(context,millis,DateUtils.FORMAT_SHOW_DATE|DateUtils.FORMAT_SHOW_WEEKDAY|DateUtils.FORMAT_ABBREV_ALL|(time?DateUtils.FORMAT_SHOW_TIME:0));
    }
    /** A due value ("2026-10-16" or "2026-10-16T18:00") as a short local date, with the time when it has one. */
    static String dueLabel(Context context,String due){
        boolean time=due.contains("T");LocalDateTime at=time?LocalDateTime.parse(due):LocalDate.parse(due).atStartOfDay();
        return when(context,at.atZone(ZoneId.systemDefault()).toInstant().toEpochMilli(),time);
    }

    // ---- item editor ----
    private void editItem(NotesStore.Item item){
        String[] due={item.due()};long[] remind={item.remindAt()};
        LinearLayout form=ListUi.column(activity);int side=ListUi.sidePadding(activity);form.setPadding(side,ListUi.dp(activity,8),side,0);
        EditText text=ListUi.field(activity,activity.getString(R.string.lists_item_hint),item.text());form.addView(text,ListUi.wide());ListUi.gap(form,12);
        TextView dueView=ListUi.secondary(activity,""),remindView=ListUi.secondary(activity,"");
        Runnable show=()->{dueView.setText(due[0].isEmpty()?activity.getString(R.string.lists_no_due):activity.getString(R.string.lists_due,dueLabel(activity,due[0])));
            remindView.setText(remind[0]<=0?activity.getString(R.string.lists_no_reminder):activity.getString(R.string.lists_reminder_at,when(activity,remind[0],true)));};
        show.run();
        form.addView(dueView);
        LinearLayout dueButtons=ListUi.row(activity);
        // Like update_list_item: a reminder that was the old due date's default follows the new due date.
        java.util.function.Consumer<String> setDue=value->{long old=ListsTools.defaultReminder(due[0],Instant.now(),ZoneId.systemDefault());
            if(remind[0]<=0||remind[0]==old)remind[0]=ListsTools.defaultReminder(value,Instant.now(),ZoneId.systemDefault());due[0]=value;show.run();};
        dueButtons.addView(ListUi.button(activity,activity.getString(R.string.lists_set_due),ListUi.Kind.TEXT,()->pickDate(due[0].isEmpty()?LocalDate.now():LocalDate.parse(due[0].substring(0,10)),
            date->setDue.accept(date+(due[0].contains("T")?due[0].substring(10):"")))));
        dueButtons.addView(ListUi.button(activity,activity.getString(R.string.lists_clear),ListUi.Kind.TEXT,()->setDue.accept("")));
        form.addView(dueButtons);ListUi.gap(form,8);
        form.addView(remindView);
        LinearLayout remindButtons=ListUi.row(activity);
        remindButtons.addView(ListUi.button(activity,activity.getString(R.string.lists_set_reminder),ListUi.Kind.TEXT,()->{
            LocalDateTime start=remind[0]>0?LocalDateTime.ofInstant(Instant.ofEpochMilli(remind[0]),ZoneId.systemDefault()):LocalDate.now().atTime(ListsTools.MORNING);
            pickDate(start.toLocalDate(),date->pickTime(start.toLocalTime(),time->{
                long at=date.atTime(time).atZone(ZoneId.systemDefault()).toInstant().toEpochMilli();
                if(at<=System.currentTimeMillis()){Toast.makeText(activity,R.string.lists_reminder_past,Toast.LENGTH_LONG).show();return;}
                remind[0]=at;show.run();if(android.os.Build.VERSION.SDK_INT>=33 && activity.checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS)!=android.content.pm.PackageManager.PERMISSION_GRANTED)activity.requestPermissions(new String[]{android.Manifest.permission.POST_NOTIFICATIONS},30);}));}));
        remindButtons.addView(ListUi.button(activity,activity.getString(R.string.lists_clear),ListUi.Kind.TEXT,()->{remind[0]=0;show.run();}));
        form.addView(remindButtons);
        ScrollView scroller=new ScrollView(activity);scroller.addView(form);
        new AlertDialog.Builder(activity).setView(scroller)
            .setPositiveButton(R.string.lists_save,(d,w)->{String value=text.getText().toString().trim();if(value.isEmpty())return;
                if(remind[0]>0 && android.os.Build.VERSION.SDK_INT>=33 && activity.checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS)!=android.content.pm.PackageManager.PERMISSION_GRANTED)activity.requestPermissions(new String[]{android.Manifest.permission.POST_NOTIFICATIONS},30);
                // Only what was edited here replaces the saved item, which may have changed while the editor was open.
                change(()->{NotesStore.Item fresh=notes.item(item.id());if(fresh==null)return null;
                    return alarmed(notes.saveItem(fresh.id(),value,fresh.done(),due[0].equals(item.due())?fresh.due():due[0],remind[0]==item.remindAt()?fresh.remindAt():remind[0]));});})
            .setNeutralButton(R.string.notes_delete,(d,w)->change(()->{notes.removeItems(Collections.singletonList(item.id()));alarms.cancel(item.id());return null;}))
            .setNegativeButton(android.R.string.cancel,null).show();
    }
    private void pickDate(LocalDate start,java.util.function.Consumer<LocalDate> done){
        new DatePickerDialog(activity,(v,y,m,d)->done.accept(LocalDate.of(y,m+1,d)),start.getYear(),start.getMonthValue()-1,start.getDayOfMonth()).show();
    }
    private void pickTime(LocalTime start,java.util.function.Consumer<LocalTime> done){
        new TimePickerDialog(activity,(v,h,m)->done.accept(LocalTime.of(h,m)),start.getHour(),start.getMinute(),android.text.format.DateFormat.is24HourFormat(activity)).show();
    }
}
