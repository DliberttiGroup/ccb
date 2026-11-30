package com.example.checkdemo

import android.app.Activity
import android.content.Intent
import android.os.Bundle
import android.widget.Button

class MainActivity : Activity() {
  override fun onCreate(savedInstanceState: Bundle?) {
    super.onCreate(savedInstanceState)
    setContentView(R.layout.activity_main)
    val s = getString(R.string.used_in_code)
    findViewById<Button>(R.id.open_detail).setOnClickListener {
      startActivity(Intent(this, DetailActivity::class.java))
    }
  }
}
