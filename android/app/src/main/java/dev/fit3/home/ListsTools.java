package dev.fit3.home;
import java.time.*;
final class ListsTools {
    static final LocalTime MORNING=LocalTime.of(9,0);
    interface Alarms {void sync(NotesStore.Item item); void cancel(String id);}
    static boolean overdue(String due,Instant now,ZoneId zone){LocalDateTime local=LocalDateTime.ofInstant(now,zone);return due.contains("T")?LocalDateTime.parse(due).isBefore(local):LocalDate.parse(due).isBefore(local.toLocalDate());}
    static long defaultReminder(String due,Instant now,ZoneId zone){if(due==null||due.isEmpty())return 0;LocalDateTime at=due.contains("T")?LocalDateTime.parse(due):LocalDate.parse(due).atTime(MORNING);long ms=at.atZone(zone).toInstant().toEpochMilli();return ms>now.toEpochMilli()?ms:0;}
}
