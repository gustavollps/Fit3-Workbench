package dev.fit3.home;

import android.app.KeyguardManager;
import android.content.*;
import android.database.Cursor;
import android.database.sqlite.*;
import android.security.keystore.*;
import android.util.Base64;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import java.util.*;
import java.util.function.LongSupplier;
import javax.crypto.*;
import javax.crypto.spec.GCMParameterSpec;

/** Private, device-key encrypted checklist storage. Reminder scheduling metadata remains accessible while locked. */
public final class NotesStore extends SQLiteOpenHelper {
    static final int MAX_ITEMS=500, MAX_LISTS=100;
    static final String LIST="list";
    public record ListInfo(String id,String name,int open,int done,long updated) {}
    public record Item(String id,String listId,String text,boolean done,String due,long remindAt,long created,long updated,long doneAt) {
        Item with(String text,boolean done,String due,long remindAt,long now){return new Item(id,listId,text,done,due,remindAt,created,now,done==this.done?doneAt:done?now:0);}
    }
    public record Reminder(String itemId,long at) {}
    private static NotesStore instance;
    public static synchronized NotesStore get(Context context){if(instance==null)instance=new NotesStore(context.getApplicationContext());return instance;}
    private final Context context;
    private final LongSupplier clock=System::currentTimeMillis;
    private NotesStore(Context context){super(context,"todo.db",null,1);this.context=context;}
    @Override public void onConfigure(SQLiteDatabase db){db.setForeignKeyConstraintsEnabled(true);}
    @Override public void onCreate(SQLiteDatabase db){
        db.execSQL("CREATE TABLE notes(id TEXT PRIMARY KEY,title TEXT NOT NULL,body TEXT NOT NULL,created INTEGER NOT NULL,updated INTEGER NOT NULL,kind TEXT NOT NULL)");
        db.execSQL("CREATE TABLE note_items(id TEXT PRIMARY KEY,note_id TEXT NOT NULL REFERENCES notes(id) ON DELETE CASCADE,seq INTEGER NOT NULL,text TEXT NOT NULL,done INTEGER NOT NULL DEFAULT 0,due TEXT NOT NULL DEFAULT '',remind_at INTEGER NOT NULL DEFAULT 0,created INTEGER NOT NULL,updated INTEGER NOT NULL,done_at INTEGER NOT NULL DEFAULT 0)");
        db.execSQL("CREATE INDEX note_items_note ON note_items(note_id,done,seq)");
    }
    @Override public void onUpgrade(SQLiteDatabase db,int oldVersion,int newVersion){throw new IllegalStateException("Unsupported to-do database upgrade");}
    private SecretKey key() throws Exception {
        KeyStore ks=KeyStore.getInstance("AndroidKeyStore");ks.load(null);
        String alias="fit3_todo_storage_v1";
        if(!ks.containsAlias(alias)) {KeyGenerator gen=KeyGenerator.getInstance("AES","AndroidKeyStore");gen.init(new KeyGenParameterSpec.Builder(alias,KeyProperties.PURPOSE_ENCRYPT|KeyProperties.PURPOSE_DECRYPT).setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).build());gen.generateKey();}
        return (SecretKey)ks.getKey(alias,null);
    }
    private String seal(String aad,String value){try{Cipher c=Cipher.getInstance("AES/GCM/NoPadding");c.init(Cipher.ENCRYPT_MODE,key());c.updateAAD(aad.getBytes(StandardCharsets.UTF_8));return Base64.encodeToString(c.getIV(),Base64.NO_WRAP)+":"+Base64.encodeToString(c.doFinal(value.getBytes(StandardCharsets.UTF_8)),Base64.NO_WRAP);}catch(Exception e){throw new IllegalStateException("The list could not be saved securely",e);}}
    private String open(String aad,String value){try{String[] p=value.split(":",2);Cipher c=Cipher.getInstance("AES/GCM/NoPadding");c.init(Cipher.DECRYPT_MODE,key(),new GCMParameterSpec(128,Base64.decode(p[0],Base64.NO_WRAP)));c.updateAAD(aad.getBytes(StandardCharsets.UTF_8));return new String(c.doFinal(Base64.decode(p[1],Base64.NO_WRAP)),StandardCharsets.UTF_8);}catch(Exception e){throw new IllegalStateException("The list could not be opened securely",e);}}
    private SQLiteDatabase db(){KeyguardManager k=(KeyguardManager)context.getSystemService(Context.KEYGUARD_SERVICE);if(k!=null&&k.isDeviceLocked())throw new IllegalStateException("Unlock your phone to use lists.");return getWritableDatabase();}
    private void touch(String id){ContentValues row=new ContentValues();row.put("updated",clock.getAsLong());db().update("notes",row,"id=?",new String[]{id});}
    private void update(String id,String title,String body){ContentValues row=new ContentValues();row.put("title",seal("note-title:"+id,title));row.put("body",seal("note-body:"+id,body));row.put("updated",clock.getAsLong());if(db().update("notes",row,"id=?",new String[]{id})==0)throw new IllegalArgumentException("No such list");}
    public synchronized void delete(String id){checkNotFixed(id);db().delete("notes","id=?",new String[]{id});}
    // ---- Lists ----
    static final List<String> FIXED_LISTS=Arrays.asList("Work","General","Groceries");
    static boolean fixedName(String name){for(String n:FIXED_LISTS)if(n.equalsIgnoreCase(name==null?"":name.trim()))return true;return false;}
    private void checkNotFixed(String id){ListInfo info=list(id);if(info!=null&&fixedName(info.name()))throw new IllegalArgumentException("This list is fixed");}
    /** Create missing built-in lists on first use, preserving existing same-name lists and their items. */
    public synchronized void ensureFixedLists(){
        SQLiteDatabase database=db();database.beginTransaction();try{
            for(String name:FIXED_LISTS){
                String id=null;for(ListInfo info:lists())if(name.equalsIgnoreCase(info.name().trim())){id=info.id();break;}
                if(id==null)insertList(name);
                else if(!list(id).name().equals(name))update(id,name,"");
            }
            database.setTransactionSuccessful();
        }finally{database.endTransaction();}
    }
    static String key(String name){
        String value=java.text.Normalizer.normalize(name==null?"":name,java.text.Normalizer.Form.NFD).replaceAll("\\p{M}+","").toLowerCase(Locale.ROOT).replaceAll("[^\\p{L}\\p{N}]+"," ").trim();
        // "my work list", "lista de compras", "to-do list" and "todo" all name the same list as "work", "compras" and "todo".
        value=value.replaceAll("^(?:my|the|minha|meu|a|o)\\s+","").replaceAll("^(?:lista|list)\\s+(?:de|do|da|of)\\s+","").replaceAll("\\s+(?:list|lists|lista|listas)$","").replaceAll("^(?:to do|to-do)$","todo");
        return value.trim();
    }
    public synchronized String createList(String name){
        String clean=name==null?"":name.trim();if(clean.isEmpty())throw new IllegalArgumentException("A list needs a name");if(clean.length()>80)throw new IllegalArgumentException("The list name is too long");
        if(findList(clean)!=null)throw new IllegalArgumentException("A list with that name already exists");
        if(lists().size()>=MAX_LISTS)throw new IllegalArgumentException("Too many lists");
        return insertList(clean);
    }
    private String insertList(String clean){
        String id=UUID.randomUUID().toString();long now=clock.getAsLong();ContentValues row=new ContentValues();
        row.put("id",id);row.put("title",seal("note-title:"+id,clean));row.put("body",seal("note-body:"+id,""));row.put("created",now);row.put("updated",now);row.put("kind",LIST);
        db().insertOrThrow("notes",null,row);return id;
    }
    public synchronized void renameList(String id,String name){
        checkNotFixed(id);
        String clean=name==null?"":name.trim();if(clean.isEmpty())throw new IllegalArgumentException("A list needs a name");if(clean.length()>80)throw new IllegalArgumentException("The list name is too long");
        String other=findList(clean);if(other!=null&&!other.equals(id))throw new IllegalArgumentException("A list with that name already exists");
        if(!isList(id))throw new IllegalArgumentException("No such list");update(id,clean,"");
    }
    private boolean isList(String id){try(Cursor c=db().rawQuery("SELECT 1 FROM notes WHERE id=? AND kind='list'",new String[]{id})){return c.moveToFirst();}}
    /** Fixed lists first, in their defined order, followed by other lists most recently changed first. */
    public synchronized List<ListInfo> lists(){
        List<ListInfo> out=new ArrayList<>();
        try(Cursor c=db().rawQuery("SELECT n.id,n.title,n.updated,(SELECT COUNT(*) FROM note_items i WHERE i.note_id=n.id AND i.done=0),(SELECT COUNT(*) FROM note_items i WHERE i.note_id=n.id AND i.done=1) FROM notes n WHERE n.kind='list' ORDER BY n.updated DESC",null)){
            while(c.moveToNext())out.add(new ListInfo(c.getString(0),open("note-title:"+c.getString(0),c.getString(1)),c.getInt(3),c.getInt(4),c.getLong(2)));
        }
        out.sort(Comparator.comparingInt(info->{int i=0;for(String name:FIXED_LISTS){if(name.equalsIgnoreCase(info.name().trim()))return i;i++;}return FIXED_LISTS.size();}));
        return out;
    }
    public synchronized ListInfo list(String id){for(ListInfo info:lists())if(info.id().equals(id))return info;return null;}
    /** The list whose name matches loosely (case, accents, a trailing "list", a leading "my"), or null. */
    public synchronized String findList(String name){
        String wanted=key(name);if(wanted.isEmpty())return null;
        List<ListInfo> all=lists();
        for(ListInfo info:all)if(info.name().trim().equalsIgnoreCase(name.trim()))return info.id();
        for(ListInfo info:all)if(key(info.name()).equals(wanted))return info.id();
        return null;
    }
    private Item item(Cursor c){
        String id=c.getString(0);
        return new Item(id,c.getString(1),open("note-item:"+id,c.getString(2)),c.getInt(3)!=0,c.getString(4),c.getLong(5),c.getLong(6),c.getLong(7),c.getLong(8));
    }
    private static final String ITEM_COLUMNS="SELECT id,note_id,text,done,due,remind_at,created,updated,done_at FROM note_items";
    /** Open items in their order, then done items, most recently completed first. */
    public synchronized List<Item> items(String listId){
        List<Item> out=new ArrayList<>();
        try(Cursor c=db().rawQuery(ITEM_COLUMNS+" WHERE note_id=? ORDER BY done,CASE WHEN done=0 THEN seq ELSE -done_at END",new String[]{listId})){while(c.moveToNext())out.add(item(c));}
        return out;
    }
    public synchronized Item item(String id){try(Cursor c=db().rawQuery(ITEM_COLUMNS+" WHERE id=?",new String[]{id})){return c.moveToFirst()?item(c):null;}}
    /** Items in any list whose text contains the query, open ones first. */
    public synchronized List<Item> searchItems(String query,boolean includeDone,int limit){
        String needle=key(query);List<Item> out=new ArrayList<>();
        try(Cursor c=db().rawQuery(ITEM_COLUMNS+(includeDone?"":" WHERE done=0")+" ORDER BY done,updated DESC",null)){
            while(c.moveToNext()&&out.size()<limit){Item item=item(c);if(needle.isEmpty()||key(item.text()).contains(needle))out.add(item);}
        }
        return out;
    }
    public synchronized String addItem(String listId,String text,String due,long remindAt){
        String clean=text==null?"":text.trim();if(clean.isEmpty())throw new IllegalArgumentException("An item needs text");if(clean.length()>500)throw new IllegalArgumentException("The item text is too long");
        SQLiteDatabase db=db();if(!isList(listId))throw new IllegalArgumentException("No such list");
        int seq;try(Cursor c=db.rawQuery("SELECT COALESCE(MAX(seq),0)+1,COUNT(*) FROM note_items WHERE note_id=?",new String[]{listId})){c.moveToFirst();seq=c.getInt(0);if(c.getInt(1)>=MAX_ITEMS)throw new IllegalArgumentException("A list can hold at most "+MAX_ITEMS+" items");}
        String id=UUID.randomUUID().toString();long now=clock.getAsLong();ContentValues row=new ContentValues();
        row.put("id",id);row.put("note_id",listId);row.put("seq",seq);row.put("text",seal("note-item:"+id,clean));row.put("due",due==null?"":due);row.put("remind_at",remindAt);row.put("created",now);row.put("updated",now);
        db.insertOrThrow("note_items",null,row);touch(listId);return id;
    }
    /** Replaces an item's text, state, due date and reminder; returns the saved item. */
    public synchronized Item saveItem(String id,String text,boolean done,String due,long remindAt){
        Item old=item(id);if(old==null)throw new IllegalArgumentException("No such item");
        String clean=text==null?"":text.trim();if(clean.isEmpty())throw new IllegalArgumentException("An item needs text");if(clean.length()>500)throw new IllegalArgumentException("The item text is too long");
        // A reminder whose moment has passed (it fired, or the item is reopened later) is dropped instead of ringing again at once.
        long now=clock.getAsLong();if(remindAt>0&&remindAt<now-60_000)remindAt=0;
        Item next=old.with(clean,done,due==null?"":due,remindAt,now);ContentValues row=new ContentValues();
        row.put("text",seal("note-item:"+id,next.text()));row.put("done",next.done()?1:0);row.put("due",next.due());row.put("remind_at",next.remindAt());row.put("updated",next.updated());row.put("done_at",next.doneAt());
        db().update("note_items",row,"id=?",new String[]{id});touch(old.listId());return next;
    }
    public synchronized void moveItem(String id,String listId){
        Item old=item(id);if(old==null)throw new IllegalArgumentException("No such item");if(!isList(listId))throw new IllegalArgumentException("No such list");if(old.listId().equals(listId))return;
        SQLiteDatabase db=db();int seq;try(Cursor c=db.rawQuery("SELECT COALESCE(MAX(seq),0)+1 FROM note_items WHERE note_id=?",new String[]{listId})){c.moveToFirst();seq=c.getInt(0);}
        ContentValues row=new ContentValues();row.put("note_id",listId);row.put("seq",seq);row.put("updated",clock.getAsLong());db.update("note_items",row,"id=?",new String[]{id});touch(old.listId());touch(listId);
    }
    public synchronized void removeItems(Collection<String> ids){
        SQLiteDatabase db=db();Set<String> lists=new HashSet<>();
        db.beginTransaction();try{for(String id:ids){Item item=item(id);if(item==null)continue;lists.add(item.listId());db.delete("note_items","id=?",new String[]{id});}db.setTransactionSuccessful();}finally{db.endTransaction();}
        for(String list:lists)touch(list);
    }
    /** Every reminder still to come for an open item. Reads only ids and times, so it works while locked (rescheduling after a reboot). */
    public synchronized List<Reminder> reminders(){
        List<Reminder> out=new ArrayList<>();
        try(Cursor c=getWritableDatabase().rawQuery("SELECT id,remind_at FROM note_items WHERE done=0 AND remind_at>0",null)){while(c.moveToNext())out.add(new Reminder(c.getString(0),c.getLong(1)));}
        return out;
    }
    /**
     * Marks a reminder as delivered; false when the item is gone, done or its reminder was moved meanwhile, so nothing should be shown.
     * Touches no personal text, so it works while locked.
     */
    public synchronized boolean reminded(String itemId,long at){
        ContentValues row=new ContentValues();row.put("remind_at",0);
        return getWritableDatabase().update("note_items",row,"id=? AND remind_at=? AND done=0",new String[]{itemId,String.valueOf(at)})>0;
    }

}
