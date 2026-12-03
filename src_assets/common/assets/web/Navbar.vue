<template>
  <nav class="navbar navbar-expand-lg navbar-sunshine">
    <div class="container-fluid">
      <a class="navbar-brand" href="./" title="Sunshine">
        <img src="/images/logo-sunshine-45.png" height="45" alt="Sunshine">
      </a>
      <button class="navbar-toggler" type="button" data-bs-toggle="collapse" data-bs-target="#navbarSupportedContent"
              aria-controls="navbarSupportedContent" aria-expanded="false" aria-label="Toggle navigation">
        <span class="navbar-toggler-icon"></span>
      </button>
      <div class="collapse navbar-collapse" id="navbarSupportedContent">
        <ul class="navbar-nav me-auto mb-2 mb-lg-0">
          <li class="nav-item">
            <a class="nav-link" href="./">
              <Home :size="18" class="icon"></Home>
              {{ $t('navbar.home') }}
            </a>
          </li>
          <li class="nav-item">
            <a class="nav-link" href="./play">
              <MonitorPlay :size="18" class="icon"></MonitorPlay>
              {{ $t('navbar.play') }}
            </a>
          </li>
          <li class="nav-item">
            <a class="nav-link" href="./pin">
              <Lock :size="18" class="icon"></Lock>
              {{ $t('navbar.pin') }}
            </a>
          </li>
          <li class="nav-item">
            <a class="nav-link" href="./apps">
              <Layers :size="18" class="icon"></Layers>
              {{ $t('navbar.applications') }}
            </a>
          </li>
          <li class="nav-item">
            <a class="nav-link" href="./featured">
              <Star :size="18" class="icon"></Star>
              {{ $t('navbar.featured') }}
            </a>
          </li>
          <li class="nav-item">
            <a class="nav-link" href="./config">
              <Settings :size="18" class="icon"></Settings>
              {{ $t('navbar.configuration') }}
            </a>
          </li>
          <li class="nav-item">
            <a class="nav-link" href="./password">
              <Shield :size="18" class="icon"></Shield>
              {{ $t('navbar.password') }}
            </a>
          </li>
          <li class="nav-item">
            <a class="nav-link" href="./troubleshooting">
              <Info :size="18" class="icon"></Info>
              {{ $t('navbar.troubleshoot') }}
            </a>
          </li>
          <li class="nav-item">
            <ThemeToggle/>
          </li>
        </ul>
        <ul class="navbar-nav ms-auto mb-2 mb-lg-0">
          <li class="nav-item">
            <a class="nav-link" href="/login" @click.prevent="logout">
              <LogOut :size="18" class="icon"></LogOut>
              {{ $t('navbar.logout') }}
            </a>
          </li>
        </ul>
      </div>
    </div>
  </nav>
</template>

<script>
import { Home, MonitorPlay, Lock, Layers, Star, Settings, Shield, Info, LogOut } from 'lucide-vue-next'
import ThemeToggle from './ThemeToggle.vue'

export default {
  components: {
    ThemeToggle,
    Home,
    MonitorPlay,
    Lock,
    Layers,
    Star,
    Settings,
    Shield,
    Info,
    LogOut
  },
  methods: {
    async logout() {
      try {
        await fetch('/api/logout', {
          method: 'POST',
          credentials: 'same-origin'
        })
      } catch (_) {
        // Redirect to login page even if request fails
      }
      window.location.replace('/login')
    }
  },
  mounted() {
    const path = document.location.pathname
    const links = this.$el?.querySelectorAll?.('a.nav-link[href]') || []
    for (const el of links) {
      const href = el.getAttribute('href')
      if (href === path || href === '.' + path) {
        el.classList.add('active')
        break
      }
    }
  }
}
</script>

<style>
/* Navbar toggler icon for dark text on light background */
.navbar-sunshine .navbar-toggler-icon {
  --bs-navbar-toggler-icon-bg: url("data:image/svg+xml,%3csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 30 30'%3e%3cpath stroke='rgba%28255, 255, 255, 0.9%29' stroke-linecap='round' stroke-miterlimit='10' stroke-width='2' d='M4 7h22M4 15h22M4 23h22'/%3e%3c/svg%3e") !important;
}
</style>
