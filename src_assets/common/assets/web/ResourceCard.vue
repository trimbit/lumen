<template>
    <div class="card">
        <div class="card-body">
            <h2>{{ $t('resource_card.resources') }}</h2>
            <p>{{ $t('resource_card.resources_desc') }}</p>
            <div class="d-flex flex-wrap gap-2 mt-4">
                <a class="btn btn-success" href="https://github.com/trimbit/lumen" target="_blank" rel="noopener noreferrer">
                  <SimpleIcon icon="GitHub" :size="18" class="icon"></SimpleIcon>
                  {{ $t('resource_card.github_repo') }}
                </a>
                <a class="btn btn-primary" href="https://github.com/trimbit/lumen/issues" target="_blank" rel="noopener noreferrer">
                  <Bug :size="18" class="icon"></Bug>
                  {{ $t('resource_card.github_issues') }}
                </a>
                <a class="btn btn-secondary" href="https://github.com/trimbit/lumen/discussions" target="_blank" rel="noopener noreferrer">
                  <MessageSquare :size="18" class="icon"></MessageSquare>
                  {{ $t('resource_card.github_discussions') }}
                </a>
            </div>
        </div>
    </div>
    <!-- Legal -->
    <div class="card mt-4">
        <div class="card-body">
            <h2>{{ $t('resource_card.legal') }}</h2>
            <p>{{ $t('resource_card.legal_desc') }}</p>
            <p class="text-muted small mb-0">{{ $t('resource_card.legal_attribution') }}</p>
            <div class="d-flex flex-wrap gap-2 mt-4">
                <a class="btn btn-danger" href="https://github.com/trimbit/lumen/blob/main/LICENSE"
                    target="_blank" rel="noopener noreferrer">
                  <FileText :size="18" class="icon"></FileText>
                  {{ $t('resource_card.license') }}
                </a>
                <a class="btn btn-danger" href="https://github.com/trimbit/lumen/blob/main/NOTICE"
                    target="_blank" rel="noopener noreferrer">
                  <AlertCircle :size="18" class="icon"></AlertCircle>
                  {{ $t('resource_card.third_party_notice') }}
                </a>
            </div>
        </div>
    </div>
</template>

<script>
import {
  AlertCircle,
  Bug,
  FileText,
  MessageSquare,
} from 'lucide-vue-next'
import SimpleIcon from './SimpleIcon.vue'

export default {
  components: {
    SimpleIcon,
    AlertCircle,
    Bug,
    FileText,
    MessageSquare,
  }
}
</script>
