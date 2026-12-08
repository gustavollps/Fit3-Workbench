package dev.fit3.home;

import android.app.Activity;
import android.content.Context;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.*;

/** Checklist views using the companion's shared typography, surfaces and controls. */
final class ListUi {
    enum Kind { PRIMARY, TEXT } enum Look { GHOST }
    static int dp(Context c,int n){return (int)(n*c.getResources().getDisplayMetrics().density+.5f);}
    static int sidePadding(Context c){return dp(c,22);}
    static int color(Context c,int id){return c.getColor(id);}
    static int attr(Context c,int id){TypedValue value=new TypedValue();c.getTheme().resolveAttribute(id,value,true);return value.data;}
    static int accent(Context c){return attr(c,R.attr.accentColor);}
    static LinearLayout column(Context c){LinearLayout l=new LinearLayout(c);l.setOrientation(LinearLayout.VERTICAL);return l;}
    static LinearLayout row(Context c){LinearLayout l=new LinearLayout(c);l.setOrientation(LinearLayout.HORIZONTAL);return l;}
    static LinearLayout.LayoutParams wide(){return new LinearLayout.LayoutParams(-1,-2);}
    static LinearLayout.LayoutParams fill(){return new LinearLayout.LayoutParams(0,-2,1);}
    static void applyInsets(View v,int a,int b,int c,int d){}
    static TextView text(Context c,String s,int size,boolean bold){TextView t=new TextView(c);t.setText(s);t.setTextColor(color(c,R.color.text));t.setTextSize(size);t.setLineSpacing(0,1.1f);if(bold)t.setTypeface(t.getTypeface(),Typeface.BOLD);return t;}
    static TextView secondary(Context c,String s){TextView t=text(c,s,14,false);t.setTextColor(color(c,R.color.text_secondary));return t;}
    static EditText field(Context c,String hint,String value){
        EditText e=new EditText(c);e.setHint(hint);e.setText(value);e.setTextSize(15);e.setTextColor(color(c,R.color.text));e.setHintTextColor(color(c,R.color.text_secondary));
        GradientDrawable background=new GradientDrawable();background.setColor(color(c,R.color.surface_raised));background.setCornerRadius(dp(c,12));e.setBackground(background);e.setPadding(dp(c,13),dp(c,13),dp(c,13),dp(c,13));return e;
    }
    static void gap(LinearLayout p,int n){View v=new View(p.getContext());p.addView(v,new LinearLayout.LayoutParams(1,dp(p.getContext(),n)));}
    static View button(Context c,String label,Kind kind,Runnable action){
        Button b=new Button(c);b.setText(label);b.setAllCaps(false);b.setStateListAnimator(null);b.setTextSize(15);b.setBackgroundResource(kind==Kind.PRIMARY?R.drawable.bg_button_primary:R.drawable.bg_button_secondary);
        b.setTextColor(kind==Kind.PRIMARY?attr(c,R.attr.onAccentColor):color(c,R.color.text));b.setMinHeight(dp(c,44));b.setMinimumHeight(dp(c,44));b.setMinWidth(0);b.setMinimumWidth(0);b.setPadding(dp(c,17),0,dp(c,17),0);b.setOnClickListener(v->action.run());return b;
    }
    static View iconButton(Context c,int icon,int description,Look look,Runnable action){
        if(description==R.string.nav_back){
            TextView b=text(c,"‹",30,true);b.setGravity(Gravity.CENTER);b.setIncludeFontPadding(false);b.setBackgroundResource(R.drawable.bg_back);b.setContentDescription(c.getString(description));b.setOnClickListener(v->action.run());return b;
        }
        ImageButton b=new ImageButton(c);b.setImageResource(description==R.string.lists_new?R.drawable.ic_list_add:description==R.string.lists_delete?R.drawable.ic_list_delete:R.drawable.ic_list_edit);
        b.setBackgroundColor(android.graphics.Color.TRANSPARENT);b.setPadding(dp(c,10),dp(c,10),dp(c,10),dp(c,10));b.setContentDescription(c.getString(description));b.setOnClickListener(v->action.run());return b;
    }
    static View topBar(Activity a,String title,View... actions){
        LinearLayout bar=row(a);bar.setGravity(Gravity.CENTER_VERTICAL);bar.setPadding(dp(a,22),dp(a,28),dp(a,22),dp(a,12));
        boolean back=actions.length>0&&a.getString(R.string.nav_back).contentEquals(actions[0].getContentDescription());int first=0;
        if(back){bar.addView(actions[0],new LinearLayout.LayoutParams(dp(a,44),dp(a,44)));first=1;}
        LinearLayout labels=column(a);TextView eyebrow=secondary(a,"FIT3 COMPANION");eyebrow.setTextSize(12);eyebrow.setLetterSpacing(.06f);labels.addView(eyebrow);
        TextView heading=text(a,title,back?19:27,true);heading.setSingleLine(true);heading.setEllipsize(TextUtils.TruncateAt.END);heading.setPadding(0,dp(a,back?2:8),0,0);labels.addView(heading);
        LinearLayout.LayoutParams lp=fill();if(back)lp.setMarginStart(dp(a,12));bar.addView(labels,lp);
        for(int i=first;i<actions.length;i++)bar.addView(actions[i],new LinearLayout.LayoutParams(dp(a,44),dp(a,44)));return bar;
    }
    static LinearLayout section(LinearLayout parent,String title){
        Context c=parent.getContext();LinearLayout card=column(c);card.setBackgroundResource(R.drawable.bg_card);card.setPadding(dp(c,18),dp(c,14),dp(c,18),dp(c,8));
        TextView heading=text(c,title,19,true);heading.setPadding(0,0,0,dp(c,6));card.addView(heading,wide());LinearLayout.LayoutParams p=wide();p.topMargin=dp(c,14);parent.addView(card,p);return card;
    }
    static void addRow(LinearLayout parent,View v){
        Context c=parent.getContext();if(parent.getChildCount()>1){View divider=new View(c);divider.setBackgroundColor(color(c,R.color.border_strong));parent.addView(divider,new LinearLayout.LayoutParams(-1,dp(c,1)));}parent.addView(v,wide());
    }
    static LinearLayout settingsRow(Context c,String title,String subtitle,Object icon,boolean arrow,boolean last,Runnable action){
        LinearLayout r=row(c);r.setGravity(Gravity.CENTER_VERTICAL);r.setMinimumHeight(dp(c,56));LinearLayout labels=column(c);TextView t=text(c,title,16,true);labels.addView(t,wide());
        if(subtitle!=null&&!subtitle.isEmpty()){TextView sub=secondary(c,subtitle);sub.setPadding(0,dp(c,3),0,0);labels.addView(sub,wide());}r.addView(labels,fill());
        if(arrow){TextView chevron=secondary(c,"›");chevron.setTextSize(26);chevron.setGravity(Gravity.CENTER);LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(dp(c,26),-2);p.setMarginStart(dp(c,8));r.addView(chevron,p);}
        r.setPadding(0,dp(c,10),0,dp(c,10));r.setBackgroundResource(R.drawable.bg_row);r.setOnClickListener(v->action.run());return r;
    }
}
