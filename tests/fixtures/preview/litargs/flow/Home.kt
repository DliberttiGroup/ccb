fun Home() {
  Column {
    Button("A", onClick = { nav("Detail", "note-42") })
    Button("B", onClick = { nav("Detail", id = 7) })
    Button("C", onClick = { nav("Detail", noteId) })
    Button("D", onClick = { nav(target, "note-42") })
  }
}
fun Detail() {
  Column { Text("Detail") }
}
